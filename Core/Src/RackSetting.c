/*
 * RackSetting.c
 *
 *  Created on: Dec 2, 2026
 *      Author: hmx2180085
 *
 *  //261209_PCE 추가 — 본 모듈 운용은 dev_SRM.h 의 TEST_PCE_RACKSETTING=1 일 때만
 *  (0 이면 기존 현장/판정 코드 경로, 본 파일 호출 배선은 컴파일에서 빠지거나 호출 안 함)
 */


#include<string.h>

#include "User_Define.h"
#include "SRM_Parameter.h"
#include "dev_SRM.h"
#include <stdio.h>
#include "uart.h"			// crcInitStrCalc
#include "alarm.h"			// getCalcTimer1ms
#include "upgrade.h"		// checkFusingString
#include "FlashSST26.h"		// ExtFlash_ReadData / ExtFlash_WriteData
#include "error_code.h"		//261209_PCE 추가 — FOUT_IMPOSSIBLE_REASON_*


// 이 파일의 로그(printf, UART4 = MCU 디버그 포트) 켜기/끄기. 1 = 켬, 0 = 끔
//   기존 DEBUG_MSG 는 TEST_DESK_MODE_FLAG(사무실 테스트, 위치 시뮬레이션 포함) 안에서만 켜지므로
//   현장 동작 모드에서도 로그를 보려고 별도 스위치로 분리했다.
#ifndef RACKSETTING_LOG
#define RACKSETTING_LOG			1
#endif

#define MAX_BAY_NODE           (MAX_BAY_COUNT + MAX_STATION_COUNT)    //306
#define MAX_LEVEL_NODE         (MAX_LEVEL_COUNT + MAX_STATION_COUNT)  //178

//좌측 우측 데이터 구분
enum
{
	LEFT = 0,		// 좌측 데이터 배열 인덱스 (ForkDepth < 0 스테이션 포함)
	RIGHT = 1,		// 우측 데이터 배열 인덱스 (ForkDepth >= 0 스테이션 포함)
};


//베이 레벨 스테이션 키
enum
{
	KIND_NONE =0,		// 노드 종류 없음 (미사용)
	KIND_BAY,			// 베이 노드 (ID = 베이 번호 1-based)
	KIND_LEVEL,			// 레벨 노드 (ID = 레벨 번호 1-based)
	KIND_STATION,		// 스테이션 노드 (ID = St_No 1-based)
};

enum
{
	OK = 0,				// 정상
	ERR_CONFIG,			// 설정 검사 실패 또는 개수 범위 밖
	ERR_OVERFLOW,		// 정렬 배열 최대 개수 초과
};


// dev_SRM.h 의 RS_KIND_* 와 값이 같아야 함 (다르면 컴파일 에러)
typedef char RsKindValueCheck[((KIND_NONE == RS_KIND_NONE) && (KIND_BAY == RS_KIND_BAY) &&
							   (KIND_LEVEL == RS_KIND_LEVEL) && (KIND_STATION == RS_KIND_STATION)) ? 1 : -1];

//포지션 정보를 확이하기 위한 구조체
typedef struct
{
	INT32S POSITION;   //mm
	INT16U ID;         //BAY/LEVEL: 1-based Station: St_No (1-based)
	INT08U KIND;		// KIND_BAY / KIND_LEVEL / KIND_STATION 중 하나
	INT08U SIDE;		// LEFT(0) / RIGHT(1)
} Rack_Setting_Information;

typedef struct
{
	// VEXI 구조체 COPY 파트
	INT16U Bay_Count;						// Vexi 베이 칸 수 (RackConfig.BayCount), 스테이션 제외
	INT16U Level_Count;						// Vexi 레벨 칸 수 (RackConfig.LvCount), 스테이션 제외
	INT32S Bay_Position[2][MAX_BAY_COUNT];	// [LEFT/RIGHT][베이 인덱스 0-based] 베이 절대 X 위치(mm)
	INT32S Level_Position[2][MAX_LEVEL_COUNT];	// [LEFT/RIGHT][레벨 인덱스 0-based] 레벨 절대 Y 위치(mm)
	INT08U Station_Count;					// 사용 스테이션 수 (StationEnv.TotalUseCnt)
	StationSet_t st[MAX_STATION_COUNT];		// Vexi 스테이션 설정 복사본 (인덱스 0 = St_No 1)
	INT32S Bay_Start, Bay_End;				// 수동 주행 시작/끝 X 위치(mm) (TravDrive.ManualDrive)
	INT32S Level_Start, Level_End;			// 수동 승강 시작/끝 Y 위치(mm) (LiftDrive.ManualDrive)
	// 오름차순 정렬 파트
	Rack_Setting_Information Alignment_Bay[2][MAX_BAY_NODE];		// [LEFT/RIGHT] 베이+스테이션 X 정렬본 (중복 제거 안 함)
	Rack_Setting_Information Alignment_Level[2][MAX_LEVEL_NODE];	// [LEFT/RIGHT] 레벨+스테이션 Y 정렬본 (중복 제거 안 함)
	INT16U Alignment_Bay_Point_Count[2];				// [LEFT/RIGHT] Alignment_Bay 에 들어있는 유효 지점(Point) 수
	INT16U Alignment_Level_Point_Count[2];				// [LEFT/RIGHT] Alignment_Level 에 들어있는 유효 지점(Point) 수

	INT08U Ready;							// 1 = 정렬본 생성 완료, 0 = 미완료 또는 재생성 중
} RackSetting_t;

static RackSetting_t Rack;		// 이 모듈의 전체 데이터 (외부 비공개, 접근은 RackSetting_* 함수로만)


///---------------------------------------------
/// 구조체 복사 데이터 재가공
///---------------------------------------------


//Input 인자: ( Rack.Alignment_Bay[s], &Rack.Alignment_Bay_Point_Count[s], Max_Bay_Node, n(새로넣을 점))
//오름차순 정렬 전용 함수
static INT08U Ascending_sort_function(Rack_Setting_Information* a, INT16U* cnt, INT16U max, Rack_Setting_Information n)
{
	INT16U i;

	//프로토콜에 정의된 카운트 숫자와 같거나 이보다 클때 에러 발생
	if(*cnt >= max)
		return ERR_OVERFLOW;

	i = *cnt;

	/*
	 * 메모리 어딘가
┌─────────────────────────────┐
│ Alignment_Bay[s][0]         │ ◄── a 가 여기(배열 시작)를 가리킴
│ Alignment_Bay[s][1]         │
│ Alignment_Bay[s][2]         │
│ ...                         │
└─────────────────────────────┘
┌─────────────────────────────┐
│ BayNode_Count[s]  =  3      │ ◄── cnt 가 여기(개수 변수)를 가리킴
└─────────────────────────────┘
        ▲
        │  호출할 때 & 를 붙인 이유:
        │  함수 안에서 (*cnt)++ 로
        │  "바깥에 있는 개수"를 직접 1 늘리려고
	 * */


	while((i>0 && (a[i-1].POSITION > n.POSITION)))
	{
		a[i] = a[i-1];
		i--;
	}

	a[i] = n;
	(*cnt)++;
	return OK;
}


// Vexi 데이터 COPY 함수
static INT08U VEXI_Copy_RackSetting_Load(void)
{
	INT16U i;

	Rack.Ready = 0;

	//사전 config 검사
	if(!Check_RackEnv_Config()) //랙 베이 카운트 레벨 카운트 값이 0보다 큰지 검사
	{
		return ERR_CONFIG;
	}
	if(!Check_CellEnv_Config()) // RackEnv_config와 동일
	{
		return ERR_CONFIG;
	}
	if(!Check_StationEnv_Config()) //토탈 사용 station이 0보다 큰지 검사
	{
		return ERR_CONFIG;
	}

	// vexi Count 데이터 저장
	Rack.Bay_Count = m_ExtSEnv0.RackConfig.BayCount;
	Rack.Level_Count = m_ExtSEnv0.RackConfig.LvCount;

	//vexi 저장데이터 적합성 검증
	if(Rack.Bay_Count == 0 || Rack.Bay_Count > MAX_BAY_COUNT)
	{
		return ERR_CONFIG;
	}

	if(Rack.Level_Count == 0 || Rack.Level_Count > MAX_LEVEL_COUNT)
	{
		return ERR_CONFIG;
	}

	// vexi Value 데이터 저장

	for(i=0; i<Rack.Bay_Count; i++)
	{
		Rack.Bay_Position[LEFT][i] = (INT32S)m_ExtSEnv0.CellConfig_Left.BayPos[i];
		Rack.Bay_Position[RIGHT][i] = (INT32S)m_ExtSEnv0.CellConfig_Right.BayPos[i];
	}
	for(i=0; i<Rack.Level_Count; i++)
	{
		Rack.Level_Position[LEFT][i] = (INT32S)m_ExtSEnv0.CellConfig_Left.LvPos[i];
		Rack.Level_Position[RIGHT][i] = (INT32S)m_ExtSEnv0.CellConfig_Right.LvPos[i];
	}

	Rack.Station_Count = m_ExtSEnv1.StationEnv.TotalUseCnt;

	if(Rack.Station_Count > MAX_STATION_COUNT)
	{
		return ERR_CONFIG;
	}

	memcpy(Rack.st, m_ExtSEnv1.StationEnv.StationSet, sizeof(StationSet_t)* Rack.Station_Count);

	Rack.Bay_Start = m_ExtSEnv2.TravDrive.ManualDrive.StartPos; //수동운전 시작 주행 범위
	Rack.Bay_End = m_ExtSEnv2.TravDrive.ManualDrive.EndPos; // 수동운전 종료 주행 범위
	Rack.Level_Start = m_ExtSEnv2.LiftDrive.ManualDrive.StartPos; // 수동운전 시작 승강 범위
	Rack.Level_End = m_ExtSEnv2.LiftDrive.ManualDrive.EndPos; // 수동운전 종료 승강 범위

	return OK;
}

// 중복 허용 오름차순 함수
static INT08U Ascending_Sort_Allowing_Duplicates_Function(void)
{
	INT16U i;
	INT08U s, r;
	Rack_Setting_Information n;

	Rack.Ready = 0;
	memset(Rack.Alignment_Bay_Point_Count, 0, sizeof(Rack.Alignment_Bay_Point_Count));
	memset(Rack.Alignment_Level_Point_Count, 0, sizeof(Rack.Alignment_Level_Point_Count));

	for(s=LEFT; s<=RIGHT; s++)
	{
		for(i=0; i<Rack.Bay_Count; i++)
		{
			n.POSITION = Rack.Bay_Position[s][i];
			n.ID = i+1; //배열 번호
			n.KIND = KIND_BAY;
			n.SIDE = s;
			r = Ascending_sort_function(Rack.Alignment_Bay[s], &Rack.Alignment_Bay_Point_Count[s], MAX_BAY_NODE, n);
			if(r)
				return r;
		}
		for(i=0; i<Rack.Level_Count; i++)
		{
			n.POSITION = Rack.Level_Position[s][i];
			n.ID = i+1;
			n.KIND = KIND_LEVEL;
			n.SIDE = s;
			r = Ascending_sort_function(Rack.Alignment_Level[s], &Rack.Alignment_Level_Point_Count[s], MAX_LEVEL_NODE, n);
			if(r)
				return r;
		}
	}

	/* 261210_PCE — 스테이션은 주행·승강 둘 다 오름차순에 넣는다.
	 * 같은 Trav에 St1@1000 / St3@4000 처럼 높이만 다른 현장도 Alignment_Level 로 수동 승강 스텝. */
	for(i=0; i<Rack.Station_Count; i++)
	{
		s=(Rack.st[i].ForkDepth<0) ? LEFT: RIGHT;
		n.ID = i+1;
		n.KIND = KIND_STATION;
		n.SIDE = s;

		n.POSITION = Rack.st[i].InPosition.TravPos;
		r = Ascending_sort_function(Rack.Alignment_Bay[s], &Rack.Alignment_Bay_Point_Count[s], MAX_BAY_NODE, n);
		if(r)
			return r;

		n.POSITION = Rack.st[i].InPosition.LiftPos;
		r = Ascending_sort_function(Rack.Alignment_Level[s], &Rack.Alignment_Level_Point_Count[s], MAX_LEVEL_NODE, n);
		if(r)
			return r;
	}
	Rack.Ready = 1;
	return OK;
}

//외부 호출 가능 함수

INT08U RackSetting_Init(void) //부팅 0x95, 0x99 수신후 호출
{
	INT08U r = VEXI_Copy_RackSetting_Load();
	if(r)
		return r;
	return Ascending_Sort_Allowing_Duplicates_Function();
}

// Rack 세팅 준비 여부
INT08U RackSetting_Isready(void)
{
	return Rack.Ready;
}

// R
INT16U RackSetting_GetBayPointCount(INT08U side)
{
	return Rack.Alignment_Bay_Point_Count[side & 1];
}

INT16U RackSetting_GetLevelPointCount(INT08U side)
{
	return Rack.Alignment_Level_Point_Count[side & 1];
}

//정렬 노드 검사 범위밖이면 0반환하고 에러

INT08U RackSetting_GetBayPoint(INT08U side, INT16U idx, INT32S* pos, INT16U* id, INT08U* kind)
{
	side &= 1;

	if(idx >= Rack.Alignment_Bay_Point_Count[side])
		return 0;
	*pos = Rack.Alignment_Bay[side][idx].POSITION;
	*id = Rack.Alignment_Bay[side][idx].ID;
	*kind = Rack.Alignment_Bay[side][idx].KIND;

	return 1;
}

INT08U RackSetting_GetLevelPoint(INT08U side, INT16U idx, INT32S* pos, INT16U* id, INT08U* kind)
{
	side &= 1;

	if(idx >= Rack.Alignment_Level_Point_Count[side])
		return 0;
	*pos = Rack.Alignment_Level[side][idx].POSITION;
	*id = Rack.Alignment_Level[side][idx].ID;
	*kind = Rack.Alignment_Level[side][idx].KIND;

	return 1;
}

///---------------------------------------------
/// 위치 판정 기준 Function
///---------------------------------------------


typedef struct
{
	INT08U Fork_Type;                                    //포크 종류(싱글딥/더블딥) 금지랙 행 판정용
	INT08U Prohibit_Count;                               //금지랙 갯수(ProhibitRack.Count)
	InhibitRackSet_t Prohibit[MAX_INH_RACK_COUNT];       //Vexi 금지랙 복사본(Row_Apply / Bay_No / Lv_No
	INT08U Ready;                                        // 1= 복사완료
} ProhibitRackExt_t;

static ProhibitRackExt_t RackExt;

// 금지랙과 포크종류 복사

static INT08U VEXI_Copy_ProhibitRackSetting_LoadExt(void)
{
	RackExt.Ready = 0;

	RackExt.Fork_Type = m_ExtSEnv.Machine.mType.Fork_Type;

	RackExt.Prohibit_Count = m_ExtSEnv1.ProhibitRack.Count;
	if(RackExt.Prohibit_Count > MAX_INH_RACK_COUNT)
	{
		return ERR_CONFIG;
	}
	memcpy(RackExt.Prohibit, m_ExtSEnv1.ProhibitRack.SetData, sizeof(InhibitRackSet_t)* RackExt.Prohibit_Count);

	RackExt.Ready = 1;
	return OK;
}


//외부 호출: 기존 RackSetting_Init() 대신 이 함수를 호출(부팅, 0x95, 0x99 금지랙 수신 후)

INT08U RackSetting_InitAll(void)
{
	INT08U r;

	RackExt.Ready = 0;

	r = RackSetting_Init();
	if(r)
		return r;

	return VEXI_Copy_ProhibitRackSetting_LoadExt();
}

//두 위치간 거리 [부호 삭제]
static INT32S Abs_Diff(INT32S a, INT32S b)
{
	return (a>b) ? (a-b) : (b-a);
}

//Kind(베이 또는 레벨) 노드 중 Position과 가장 가까운 노드 표기, 거리가 같으면 위치가 작은 쪽, 없으면 0
static INT16U Nearest_ID(const Rack_Setting_Information* a, INT16U cnt, INT32S cur_pos, INT08U kind)
{
	INT16U i;
	INT16U id = 0;
	INT32S d;
	INT32S dmin = 0X7FFFFFFF;

	for(i = 0; i < cnt; i++)
	{
		if(a[i].KIND != kind)
			continue;

		d=Abs_Diff(a[i].POSITION, cur_pos);
		if(d < dmin)
		{
			dmin = d;
			id = a[i].ID;
		}
	}

	return id;
}

//금지랙 칸인지 검사(기존 Check_Prohibit_Rack과 동일 규칙)
//   항목의 Bay_No/Lv_No 가 0 이면 "전체", Row_Apply 가 0 이면 "모든 행"
//   칸의 행: 좌측 = 1, 우측 = 싱글딥 2 / 더블딥 4 (기존 PosFork1.Row_ID 와 같은 규칙)

static INT08U Is_Station_Blocked(INT08U side, INT16U bay, INT08U level);	// 파일 맨 아래에 정의 (스테이션 점유 범위)

// Vexi 금지랙만 (스테이션 FROM/TO 점유는 포함하지 않음) — 1번 스캔에서 독립 검사용
static INT08U Is_ProhibitRackOnly(INT08U side, INT16U bay, INT08U level)
{
	INT08U i;
	INT08U cell_row;
	INT08U row;

	if(!RackExt.Ready)
		return 0;

	cell_row = (side == LEFT) ? 1 : ((RackExt.Fork_Type == FORK_TYPE_SINGLE_DEEP) ? 2 : 4);
	for(i=0; i<RackExt.Prohibit_Count; i++)
	{
		row = RackExt.Prohibit[i].Row_Apply;
		if((row == 0) && (RackExt.Prohibit[i].Bay_No == 0) && (RackExt.Prohibit[i].Lv_No == 0))
			continue;		// 빈 항목
		if(!(((RackExt.Prohibit[i].Bay_No == bay) && (RackExt.Prohibit[i].Lv_No == level)) ||
			 ((RackExt.Prohibit[i].Bay_No == bay) && (RackExt.Prohibit[i].Lv_No == 0)) ||
			 ((RackExt.Prohibit[i].Bay_No == 0) && (RackExt.Prohibit[i].Lv_No == level))))
			continue;		// 이 칸이 아님
		if(row == 0)
			return 1;
		if(RackExt.Fork_Type == FORK_TYPE_SINGLE_DEEP)
		{
			if(cell_row == row)
				return 1;
		}
		else if((RackExt.Fork_Type == FORK_TYPE_DOUBLE_DEEP_2POS) || (RackExt.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS))
		{
			if(row == 1)
			{
				if(cell_row == 1)
					return 1;
			}
			else if(row == 2)
			{
				if((cell_row == 1) || (cell_row == 2))
					return 1;
			}
			else if(row == 3)
			{
				if((cell_row == 3) || (cell_row == 4))
					return 1;
			}
			else if(row == 4)
			{
				if(cell_row == 4)
					return 1;
			}
		}
	}
	return 0;
}

static INT08U Is_Prohibited(INT08U side, INT16U bay, INT08U level)
{
	if(Is_ProhibitRackOnly(side, bay, level))
		return 1;
	return Is_Station_Blocked(side, bay, level);	// Vexi 금지랙에 없으면 스테이션이 차지한 칸인지 추가 검사
}
#if TEST_PCE_STATION_SDIM_FORCE		/* 261210_PCE — SdimRange 는 파일 하단에 있어 forward 선언 */
static INT08U Locate_StByForcedSdim(INT08U side, INT32S cur_bay_pos, INT32S cur_level_pos,
									INT32S bay_tol, INT32S level_tol);
#endif

// 현재 위치 판정
//   베이/레벨 번호는 항상 가장 가까운 번호를 표시하고,
//   스테이션 값과 일치하면 스테이션 번호(st_no)를 추가로 표시 (일치하지 않으면 0)
//   bay_tol / level_tol : 일치로 보는 허용 거리(mm)
//   스테이션 승강 위치는 상위치(LiftPos + LevelUpOffset), 하위치(LiftPos + LevelDnOffset) 둘 중 하나와 일치하면 인정
// 반환 : 1 = 유효, 0 = 아직 준비 안 됨 (호출하는 쪽이 기존 결과를 써야 함)
INT08U RackSetting_Locate(INT08U side, INT32S cur_bay_pos, INT32S cur_level_pos,
						  INT32S bay_tol, INT32S level_tol,
						  INT08U* st_no, INT16U* bay_no, INT08U* level_no)
{
	INT16U i;
	INT32S lift_up, lift_dn;
	*st_no = 0;
	*bay_no = 0;
	*level_no = 0;
	if(!Rack.Ready)
		return 0;
	side &= 1;
	*bay_no = Nearest_ID(Rack.Alignment_Bay[side], Rack.Alignment_Bay_Point_Count[side], cur_bay_pos, KIND_BAY);
	*level_no = (INT08U)Nearest_ID(Rack.Alignment_Level[side], Rack.Alignment_Level_Point_Count[side], cur_level_pos, KIND_LEVEL);
	for(i=0; i<Rack.Station_Count; i++)
	{
		if(((Rack.st[i].ForkDepth < 0) ? LEFT : RIGHT) != side)
			continue;
		if(Abs_Diff(Rack.st[i].InPosition.TravPos, cur_bay_pos) > bay_tol)
			continue;
		lift_up = Rack.st[i].InPosition.LiftPos + (INT32S)Rack.st[i].LevelUpOffset;
		lift_dn = Rack.st[i].InPosition.LiftPos + (INT32S)Rack.st[i].LevelDnOffset;
		if((Abs_Diff(lift_up, cur_level_pos) <= level_tol) ||
		   (Abs_Diff(lift_dn, cur_level_pos) <= level_tol))
		{
			*st_no = i + 1;
			break;
		}
	}

#if TEST_PCE_STATION_SDIM_FORCE		/* 261210_PCE 추가 — FROM~TO 구간 안이면 St 인식 */
	if(*st_no == 0)
		*st_no = Locate_StByForcedSdim(side, cur_bay_pos, cur_level_pos, bay_tol, level_tol);
#endif
	return 1;
}

// 수동 이동 후보 하나를 검사해서, 진행 방향에서 가장 가까운 후보를 기억한다 (StepBay / StepLevel 공용)
static void Step_Pick(INT08U forward, INT32S cur, INT32S margin, INT32S pos, INT16U id, INT08U kind,
					  INT08U* found, INT32S* best_pos, INT16U* best_id, INT08U* best_kind)
{
	if(forward)
	{
		if(pos < (cur + margin))
			return;
		if(*found && (pos >= *best_pos))
			return;
	}
	else
	{
		if(pos > (cur - margin))
			return;
		if(*found && (pos <= *best_pos))
			return;
	}
	*found = 1;
	*best_pos = pos;
	*best_id = id;
	*best_kind = kind;
}

// 수동 주행(베이 이동): 지금 레벨 칸 기준으로 다음/이전에 설 위치를 찾음
//   서는 곳 : 막히지 않은 베이, 스테이션 정위치(항상), 수동 주행 시작/끝 위치 (기존 Create_Reference_Position 의 주행 순서와 같음)
//             막힌 베이(금지랙 + 스테이션 점유)만 건너뜀.
//   시작/끝 위치는 Vexi 에서 설정한 값이고, 두 값이 모두 0이 아닐 때만 서는 곳에 넣는다.
//             범위를 벗어난 명령의 알람은 기존 로직(수동 이동 명령 처리부)이 그대로 판단한다. 여기서는 건드리지 않음.
//   forward : 1 = 위치가 커지는 방향, 0 = 작아지는 방향
//   margin  : 이미 도착한 것으로 보는 거리 (이 거리 안의 위치는 건너뜀)
//   level_no: 지금 있는 레벨 번호 (금지랙 검사용)
// 반환 : 1 = 찾음, 0 = 없음 (맨 끝이거나 준비 안 됨)
//   target_pos  : 이동할 주행 위치(mm)
//   target_id   : 베이면 베이 번호, 스테이션이면 St_No, 시작/끝 위치면 0
//   target_kind : KIND_BAY / KIND_STATION / KIND_NONE(= 수동 시작/끝 위치)  (필요 없으면 NULL)
/* 261210_PCE — 아래 Sdim/Cell 뒤에 정의. 점유·2축 구역 판별 */
static INT08U Level_Lift_Eaten_At_Trav(INT08U side, INT08U level, INT32S cur_trav, INT32S trav_tol);
static INT08U Station_Column_Overlaps_Rack(INT08U side, INT32S cur_trav_pos, INT32S trav_tol);
static INT08U Abs_In_Rack_2D(INT08U side, INT32S trav_mm, INT32S lift_mm);
static INT08U Abs_In_Station_Occupy_Side(INT08U side, INT32S trav_mm, INT32S lift_mm, INT08U* st_no);

// 수동 주행: 오름차순 배열(St점 + Bay)에서 다음 점.  //261210_PCE
//   지금 레벨 기준으로 막힌 칸만 스킵 → 같은 배열이라도
//   Lv2: B1→B2→B3→St1→B6 / Lv1: B1→B2→B3→B4→B5→B6 처럼 달라질 수 있음
//   (St 점유·금지는 베이×레벨 2D. 주행축만으로 베이를 통째 지우지 않음)
INT08U RackSetting_StepBay(INT08U side, INT08U forward, INT32S cur_bay_pos, INT32S margin,
						   INT08U level_no, INT32S* target_pos, INT16U* target_id, INT08U* target_kind)
{
	INT16U i;
	INT16U n;
	INT08U lv;
	INT08U bay_blocked;
	const Rack_Setting_Information* a;
	INT08U found = 0;
	INT32S best_pos = 0;
	INT16U best_id = 0;
	INT08U best_kind = KIND_NONE;

	if(!Rack.Ready || !RackExt.Ready)
		return 0;
	side &= 1;
	a = Rack.Alignment_Bay[side];
	n = Rack.Alignment_Bay_Point_Count[side];
	for(i=0; i<n; i++)
	{
		if((a[i].KIND != KIND_BAY) && (a[i].KIND != KIND_STATION))
			continue;
		if(a[i].KIND == KIND_BAY)
		{
			if(level_no != 0)
			{
				if(Is_Prohibited(side, a[i].ID, level_no))
					continue;
			}
			else
			{
				/* 레벨 미지: 어느 레벨에서든 막히면 스킵(보수) */
				bay_blocked = 0;
				for(lv = 1; lv <= Rack.Level_Count; lv++)
				{
					if(Is_Prohibited(side, a[i].ID, lv))
					{
						bay_blocked = 1;
						break;
					}
				}
				if(bay_blocked)
					continue;
			}
		}
		Step_Pick(forward, cur_bay_pos, margin, a[i].POSITION, a[i].ID, a[i].KIND,
				  &found, &best_pos, &best_id, &best_kind);
	}
	if((Rack.Bay_Start != 0) && (Rack.Bay_End != 0))
	{
		Step_Pick(forward, cur_bay_pos, margin, Rack.Bay_Start, 0, KIND_NONE, &found, &best_pos, &best_id, &best_kind);
		Step_Pick(forward, cur_bay_pos, margin, Rack.Bay_End, 0, KIND_NONE, &found, &best_pos, &best_id, &best_kind);
	}
	if(!found)
		return 0;
	*target_pos = best_pos;
	*target_id = best_id;
	if(target_kind)
		*target_kind = best_kind;
	return 1;
}

// 수동 승강: 오름차순 배열 + (주행·승강 동시) 구역 판별  //261210_PCE
//   · 비간섭 St 구역(점유∩랙=∅, 지금 좌표가 St 영역/같은 Trav): 같은 Trav St 높이만
//   · 랙 구역 또는 St가 랙을 먹음: St(같은 Trav) + 레벨(먹힌 레벨·금지 스킵) 높이순
INT08U RackSetting_StepLevel(INT08U side, INT08U forward, INT32S cur_level_pos, INT32S offset, INT32S margin,
							 INT16U bay_no, INT08U has_goods,
							 INT32S cur_trav_pos, INT32S trav_tol,
							 INT32S* target_pos, INT08U* target_level, INT08U* target_kind)
{
	INT16U i;
	INT16U n;
	const Rack_Setting_Information* a;
	INT08U found = 0;
	INT32S best_pos = 0;
	INT16U best_id = 0;
	INT08U best_kind = KIND_NONE;
	INT08U at_st_trav = 0;
	INT08U in_st_body = 0;
	INT08U in_rack_2d = 0;
	INT08U st_eats_rack = 0;
	INT08U independent_st_zone = 0;
	INT08U use_levels = 0;
	INT08U st_side;
	INT08U st_hit = 0;
	INT32S st_lift;
	INT32S lift_tol;

	(void)has_goods;

	if(!Rack.Ready || !RackExt.Ready)
		return 0;
	side &= 1;
	if(trav_tol < 0)
		trav_tol = -trav_tol;
	lift_tol = trav_tol;		/* 호출부가 승강 tol 을 안 넘기면 주행 tol 과 동일 폭 */

	for(i = 0; i < Rack.Station_Count; i++)
	{
		st_side = (Rack.st[i].ForkDepth < 0) ? LEFT : RIGHT;
		if(st_side != side)
			continue;
		if(Abs_Diff(Rack.st[i].InPosition.TravPos, cur_trav_pos) <= trav_tol)
		{
			at_st_trav = 1;
			break;
		}
	}

	in_st_body = Abs_In_Station_Occupy_Side(side, cur_trav_pos, cur_level_pos, &st_hit);
	in_rack_2d = Abs_In_Rack_2D(side, cur_trav_pos, cur_level_pos);
	if(at_st_trav || in_st_body)
		st_eats_rack = Station_Column_Overlaps_Rack(side, cur_trav_pos, trav_tol);

	/* 비간섭: St 주행(또는 몸통)에 있으면서 랙 2D·점유겹침 없음 → 레벨 안 봄 */
	independent_st_zone = ((at_st_trav || in_st_body) && !st_eats_rack && !in_rack_2d);
	use_levels = !independent_st_zone;

	a = Rack.Alignment_Level[side];
	n = Rack.Alignment_Level_Point_Count[side];
	for(i = 0; i < n; i++)
	{
		if(a[i].KIND == KIND_STATION)
		{
			if((a[i].ID == 0) || (a[i].ID > Rack.Station_Count))
				continue;
			st_side = (Rack.st[a[i].ID - 1].ForkDepth < 0) ? LEFT : RIGHT;
			if(st_side != side)
				continue;
			if(Abs_Diff(Rack.st[a[i].ID - 1].InPosition.TravPos, cur_trav_pos) > trav_tol)
				continue;
			st_lift = Rack.st[a[i].ID - 1].InPosition.LiftPos;
			Step_Pick(forward, cur_level_pos, margin, st_lift,
					  a[i].ID, KIND_STATION, &found, &best_pos, &best_id, &best_kind);
		}
		else if(a[i].KIND == KIND_LEVEL)
		{
			if(!use_levels)
				continue;
			if((bay_no != 0) && Is_Prohibited(side, bay_no, (INT08U)a[i].ID))
				continue;
			/* 이 Trav 열에서만 St/금지가 먹인 레벨 스킵 — Bay2 열로 전파 안 함 */
			if(Level_Lift_Eaten_At_Trav(side, (INT08U)a[i].ID, cur_trav_pos, trav_tol))
				continue;
			Step_Pick(forward, cur_level_pos, margin, a[i].POSITION + offset, a[i].ID, KIND_LEVEL,
					  &found, &best_pos, &best_id, &best_kind);
		}
	}
	(void)lift_tol;
	if((Rack.Level_Start != 0) && (Rack.Level_End != 0))
	{
		Step_Pick(forward, cur_level_pos, margin, Rack.Level_Start, 0, KIND_NONE, &found, &best_pos, &best_id, &best_kind);
		Step_Pick(forward, cur_level_pos, margin, Rack.Level_End, 0, KIND_NONE, &found, &best_pos, &best_id, &best_kind);
	}
	if(!found)
		return 0;
	*target_pos = best_pos;
	*target_level = (INT08U)best_id;
	if(target_kind)
		*target_kind = best_kind;
	return 1;
}


///---------------------------------------------
/// 스테이션 점유 범위(가로/높이) 설정 + 금지칸 판정  (파일 맨 아래 추가분)
///---------------------------------------------
//
// 목적 : 랙장 안에 있는 스테이션이 베이/레벨 몇 칸을 차지하는지 Vexi 에는 값이 없으므로,
//        Vexi 디버그 화면의 입력칸으로 스테이션의 주행/승강 시작 위치와 끝 위치(mm)를 받아 저장하고
//        그 범위 안에 들어오는 베이/레벨 칸을 금지칸처럼 건너뛰게 한다. (프로토콜 변경 없음)
//        저장하는 값은 정위치 대비 거리가 아니라 입력한 위치 값 그대로(절대값)다.
//        좌/우 구분은 Vexi 스테이션 설정의 포크 부호(ForkDepth)를 쓴다.  + = 우측, - = 좌측
//
// [사용방법]  Vexi > D.Debug > Developer 화면 오른쪽 아래 1~10 입력칸 + [제어] 버튼 (칸마다 따로 [제어])
//   전제 : 장비가 Setup 모드 (Force 모드는 안 됨)
//   4번 칸은 원래 모드 비밀번호 칸 (9300 = 위치제어 모드, 0 = 해제). 여기에 편집 시작 코드를 추가했다.
//   1) 4번 칸에 (1000 + 스테이션번호) 입력 후 [제어]          예) 3번 스테이션 = 1003  (편집 시작, 위치제어 모드는 꺼짐)
//   2) 5번 칸 = 0 : 주행 값 저장,  1 : 승강 값 저장            입력 후 [제어]   (2 : 이 스테이션 점유 삭제)
//   3) 6번 칸 = 시작 위치(mm)                                  입력 후 [제어]
//   4) 7번 칸 = 끝 위치(mm)                                    입력 후 [제어]  -> 이 순간 검사 후 바로 플래시 저장
//      (시작/끝 순서는 상관없음. 시작이 더 크면 자동으로 바꿔서 계산)
//   5) 같은 스테이션의 다른 축은 2)~4) 를 반복.  다른 스테이션은 4번 칸에 새 번호.
//   6) 4번 칸에 0 또는 9300 등 다른 값 입력 후 [제어]  -> 편집 종료 (그 값은 원래대로 처리됨. 9300 = 위치제어 모드)
//   - 7번 칸 입력 때 아래 중 하나라도 해당하면 이번 입력은 무시하고 로그에 ALARM 을 남긴다 (저장 안 함).
//        축(5번 칸) 미기입/무효, 시작(6번 칸) 미기입/무효, 끝(7번 칸) 무효, 시작 = 끝
//        무효한 값 = 1 ~ SDIM_POS_MAX_MM 범위 밖.  (0 = 미기입 취급)
//   - 한 번 입력(7번 칸)이 끝나면 축/시작 값은 지워진다 -> 다음 입력 때 5번, 6번 칸부터 다시 입력.
//   - 주행/승강 두 축 모두 저장돼야 점유로 인정한다 (한 축만 저장하면 점유 없음 + 경고 로그).
//   - 5, 6, 7번 칸은 원래 다른 명령(5번 = 브레이크 등)이 있는 칸이라 "편집 중에만" 이 모듈이 가져간다.
//   - 10분 동안 입력이 없거나 Setup 모드가 끝나면 자동 종료.
//   [왼쪽 상태칸] DEBUG_STR_63 = 지금 편집 St 번호(1~50, 아니면 0)
//                 DEBUG_STR_64 = 그 St 주행+승강 FROM~TO 네 값 저장 완료면 1, 아니면 0 (St 바꾸면 그 St 기준으로 갱신)
//
// [판정 기준]
//   주행 점유 구간 = 저장한 주행 시작 ~ 주행 끝  (작은 값 ~ 큰 값)
//   승강 점유 구간 = 저장한 승강 시작 ~ 승강 끝  (작은 값 ~ 큰 값)
//   베이/레벨 공통 : 칸 경계 = 이웃한 두 칸 Vexi 위치의 한가운데 (좌/우 따로). 공백/겹침 없음.
//                   맨 앞 칸 바깥 끝 = 위치 - (다음 칸까지 거리)/2, 맨 뒤 칸 바깥 끝 = 위치 + (앞 칸까지 거리)/2.
//                   칸 범위가 스테이션 구간과 겹치면 침범, 딱 닿기만 하면 침범 아님(경고 로그).
//   베이와 레벨이 모두 침범인 칸 = 스테이션이 차지한 칸 = 건너뜀
//
// [연결 위치]  (헤더 파일이 없어서 공개 함수 선언은 dev_SRM.h 에 있다)
//   (1) com_tml.c  rxFuncControlReq() : switch 앞에서 RackSetting_FuncCtrl() 호출.
//       처리했으면 pCtrl->Index 를 0 으로 바꿔 기존 switch(시뮬레이션/실기 둘 다)에 걸리지 않게 한다.
//   (2) RackSetting_InitFull() 호출 : main.c Load_ExtFlash_Setting() 끝(부팅),
//       com_tml.c 의 랙설정/셀설정/스테이션설정/금지랙 수신 처리 끝, 랙환경 초기화(Clear) 처리 끝.
//   (3) dev_SRM.c  Check_Prohibit_Rack() 끝에서 RackSetting_IsStationCellRow() 호출 (스테이션 점유 칸 = 금지칸).
//       Check_Order_Prohibit_Rack / _1 / Check_Task_Prohibit_Rack 의 "금지랙 0개면 검사 생략" 조기 반환은
//       RackSetting_HasStationBlock() 가 0 일 때만 적용되게 바꿨다.
//   점유 값을 하나도 입력하지 않으면(저장 안 함) 위 3곳 모두 기존과 같은 결과가 나온다.
//
// [저장 위치]  외부 플래시 ExtFlashSEnv1(4KB) 의 Reserved[1024] 앞부분 806바이트 사용.
//   "SDm3"(4) + 스테이션 50개 x 16바이트 + CRC(2).  CRC = 저장된 값이 깨졌는지 확인하는 검사값
//   (기존 Station/Prohibit 과 같은 crcInitStrCalc 사용). 기존 저장 함수는 4KB 전체를 읽고 다시 쓰므로 안 지워진다.

#define SDIM_INIT_CODE			("SDm3")		// 이 블록이 저장된 적 있는지 표시하는 4글자 (이전 방식의 "SDim"/"SDm2" 블록은 무시됨)
#define SDIM_CODE_SELECT		(1000)			// 4번 칸: 1001~1050 = 스테이션 1~50 편집 시작 (다른 값 = 편집 종료)
#define SDIM_AXIS_TRAV			(0)				// 5번 칸: 0 = 주행 값 저장
#define SDIM_AXIS_LIFT			(1)				// 5번 칸: 1 = 승강 값 저장
#define SDIM_AXIS_CLEAR			(2)				// 5번 칸: 2 = 이 스테이션 점유 삭제
#define SDIM_AXIS_NONE			(0xFF)			// 5번 칸 미기입 상태
#define SDIM_POS_MAX_MM			(300000)		// 위치 입력 허용 최대값 (1 ~ 이 값, 0 은 미기입 취급)
#define SDIM_TIMEOUT_MS			(600 * 1000)	// 입력 없으면 자동 종료 (10분, 기존 9300 모드와 동일)
/* Vexi D.Debug Developer 왼쪽 상태칸 (TITLE_TEST.INI 이름만 바꿔도 됨)
 *   63 = 지금 편집 중인 스테이션 번호 (1~50, 편집 아니면 0)
 *   64 = 그 스테이션 주행 FROM~TO + 승강 FROM~TO 네 값 저장 완료면 1, 아니면 0 */
#define SDIM_DBG_ST_NO			(DEBUG_STR_63)
#define SDIM_DBG_DONE			(DEBUG_STR_64)
typedef struct __attribute__((__packed__))
{
	INT32S TravStart;	// 주행 시작 위치(mm, 입력값 그대로)
	INT32S TravEnd;		// 주행 끝 위치(mm)
	INT32S LiftStart;	// 승강 시작 위치(mm)
	INT32S LiftEnd;		// 승강 끝 위치(mm)
} StDim_t;				// 16 bytes

typedef struct __attribute__((__packed__))
{
	INT08U InitCode[4];
	StDim_t Dim[MAX_STATION_COUNT];
	INT16U DataCRC;		// (CRC 는 STM32 HAL 매크로 이름이라 사용 불가)
} StDimBlock_t;			// 4 + 800 + 2 = 806 bytes

// 플래시 Reserved[1024] 안에 들어가는지 컴파일 때 검사 (넘으면 배열 크기가 -1 이라 에러)
typedef char StDimBlockSizeCheck[(sizeof(StDimBlock_t) <= sizeof(((ExtFlashSEnv1*)0)->Reserved)) ? 1 : -1];

typedef struct
{
	INT08U Valid;				// 1 = 점유 범위 사용
	INT08U Side;				// LEFT / RIGHT
	INT32S TravStart, TravEnd;	// 주행 점유 구간(mm)
	INT32S LiftStart, LiftEnd;	// 승강 점유 구간(mm)
} SdimRange_t;

static StDim_t Sdim[MAX_STATION_COUNT];				// 적용 중인 값 (저장된 값)
static StDim_t SdimEdit[MAX_STATION_COUNT];			// 편집 중인 값 (저장 전까지 적용 안 됨)
static SdimRange_t SdimRange[MAX_STATION_COUNT];	// Sdim + Vexi 스테이션 좌표로 계산한 점유 구간
static INT08U Sdim_Mode;							// 0 = 편집 안 함, 1~50 = 편집 중인 스테이션 번호
static INT32U Sdim_Timer;							// 마지막 입력 시각 (자동 종료용)
static INT08U Sdim_Axis = SDIM_AXIS_NONE;			// 5번 칸으로 받은 축 (미기입 = SDIM_AXIS_NONE)

#if TEST_PCE_STATION_SDIM_FORCE		/* 261210_PCE — Locate 용 (SdimRange 정의 이후) */
static INT08U Locate_StByForcedSdim(INT08U side, INT32S cur_bay_pos, INT32S cur_level_pos,
									INT32S bay_tol, INT32S level_tol)
{
	INT16U i;
	INT32S trav_lo, trav_hi, lift_lo, lift_hi;

	for(i = 0; i < Rack.Station_Count; i++)
	{
		if(!SdimRange[i].Valid)
			continue;
		if(SdimRange[i].Side != side)
			continue;
		trav_lo = SdimRange[i].TravStart - bay_tol;
		trav_hi = SdimRange[i].TravEnd + bay_tol;
		lift_lo = SdimRange[i].LiftStart - level_tol;
		lift_hi = SdimRange[i].LiftEnd + level_tol;
		if((cur_bay_pos >= trav_lo) && (cur_bay_pos <= trav_hi) &&
		   (cur_level_pos >= lift_lo) && (cur_level_pos <= lift_hi))
			return (INT08U)(i + 1);
	}
	return 0;
}
#endif

// (3) 티칭 점 ↔ 스테이션 FROM/TO 연결 뷰 (저장 합치기 아님, Init/Sdim 갱신 때 다시 만듦)
static RackSetting_StLink_t StLink[MAX_STATION_COUNT];
static INT08U StLink_Ready;
static void LinkView_Rebuild(void);
static INT32S Sdim_Start;							// 6번 칸으로 받은 시작 위치 (유효할 때만 Sdim_StartSet = 1)
static INT08U Sdim_StartSet;

// 입력 가능한 상태인지 (Setup 모드이고 Force 가 아닐 때만)
static INT08U Sdim_Gate(void)
{
	return ((m_St.SRM_Mode.Bit.Setup == 1) && (m_St.SRM_Mode.Bit.Force == 0)) ? 1 : 0;
}

/* 주행 FROM~TO + 승강 FROM~TO 가 모두 들어가 있으면 1 (점유 인정 조건과 동일) */
static INT08U Sdim_IsAxisPairDone(const StDim_t* d)
{
	if((d->TravStart == 0) && (d->TravEnd == 0))
		return 0;
	if((d->LiftStart == 0) && (d->LiftEnd == 0))
		return 0;
	return 1;
}

/* Developer 왼쪽 63/64 갱신: 현재 St 번호 + 그 St 네 값 완료 여부 */
static void Sdim_UpdateDebugStatus(void)
{
	INT08U done = 0;

	if(Sdim_Mode != 0)
		done = Sdim_IsAxisPairDone(&SdimEdit[Sdim_Mode - 1]);

	Set_TestStatus(SDIM_DBG_ST_NO, (INT32S)Sdim_Mode);
	Set_TestStatus(SDIM_DBG_DONE, (INT32S)done);
}

// 칸(베이 또는 레벨)과 스테이션 구간(st_lo ~ st_hi)의 관계
//   칸 범위 = 이웃한 두 칸 위치의 한가운데가 경계 (예: 1000 / 2100 / 3100 -> 경계 1550, 2600). 공백도 겹침도 없다.
//     맨 앞 칸의 바깥쪽 끝 = 위치 - (다음 칸까지 거리)/2, 맨 뒤 칸의 바깥쪽 끝 = 위치 + (앞 칸까지 거리)/2  (좌/우 따로)
//   반환 : 0 = 안 겹침, 1 = 겹침(침범), 2 = 딱 닿기만 함 (침범 아님, 경고 대상)
//   소수(.5)가 안 생기게 모든 값을 2배로 놓고 비교한다.
//   칸이 1개뿐이거나 간격이 0이라 못 구하면 칸 위치(점)가 구간 안에 있을 때만 겹침으로 본다 (예전 방식).
//   pos : 그 쪽(좌/우)의 칸 위치 배열(0-based), count : 칸 수, idx : 볼 칸(0-based)
static INT08U Cell_Relation(const INT32S* pos, INT16U count, INT16U idx, INT32S st_lo, INT32S st_hi)
{
	INT32S pos2, cell_lo2, cell_hi2, st_lo2, st_hi2, tmp;

	if(idx >= count)
		return 0;

	pos2 = 2 * pos[idx];
	cell_lo2 = pos2;
	cell_hi2 = pos2;
	if(count >= 2)
	{
		// 칸 경계 = 이웃한 두 칸 위치의 한가운데 (2배 좌표라 합이 곧 경계).
		// 맨 앞 칸의 바깥쪽 끝 = 위치 - (다음 칸까지 거리)/2, 맨 뒤 칸의 바깥쪽 끝 = 위치 + (앞 칸까지 거리)/2
		cell_lo2 = (idx > 0) ? (pos[idx - 1] + pos[idx]) : (3 * pos[idx] - pos[idx + 1]);
		cell_hi2 = ((idx + 1) < count) ? (pos[idx] + pos[idx + 1]) : (3 * pos[idx] - pos[idx - 1]);
		if(cell_lo2 > cell_hi2)
		{
			tmp = cell_lo2;
			cell_lo2 = cell_hi2;
			cell_hi2 = tmp;
		}
	}
	st_lo2 = 2 * st_lo;
	st_hi2 = 2 * st_hi;

	if(cell_lo2 == cell_hi2)
		return ((pos2 >= st_lo2) && (pos2 <= st_hi2)) ? 1 : 0;

	if((st_lo2 < cell_hi2) && (st_hi2 > cell_lo2))
		return 1;
	if((st_lo2 <= cell_hi2) && (st_hi2 >= cell_lo2))
		return 2;
	return 0;
}

// 베이 번호(1-based)용
static INT08U Bay_Cell_Relation(INT08U side, INT16U bay, INT32S st_lo, INT32S st_hi)
{
	if((bay == 0) || (bay > Rack.Bay_Count))
		return 0;
	return Cell_Relation(Rack.Bay_Position[side & 1], Rack.Bay_Count, bay - 1, st_lo, st_hi);
}

// 레벨 번호(1-based)용
static INT08U Level_Cell_Relation(INT08U side, INT16U level, INT32S st_lo, INT32S st_hi)
{
	if((level == 0) || (level > Rack.Level_Count))
		return 0;
	return Cell_Relation(Rack.Level_Position[side & 1], Rack.Level_Count, level - 1, st_lo, st_hi);
}

/* 261210_PCE — 이 Trav 열에서만: St 승강점유가 레벨을 먹으면 1
 *  (St1 열의 섞인 줄 ≠ Bay2 열. Bay2 는 St 주행침범 없으면 레벨 1~N 그대로) */
static INT08U Level_Lift_Eaten_At_Trav(INT08U side, INT08U level, INT32S cur_trav, INT32S trav_tol)
{
	INT08U i;
	INT08U st_side;
	INT08U trav_hit;

	side &= 1;
	if((level == 0) || (level > Rack.Level_Count))
		return 0;
	if(trav_tol < 0)
		trav_tol = -trav_tol;

	for(i = 0; i < Rack.Station_Count; i++)
	{
		st_side = (Rack.st[i].ForkDepth < 0) ? LEFT : RIGHT;
		if(st_side != side)
			continue;

		trav_hit = 0;
		if(Abs_Diff(Rack.st[i].InPosition.TravPos, cur_trav) <= trav_tol)
			trav_hit = 1;
		else if(SdimRange[i].Valid &&
				(cur_trav >= SdimRange[i].TravStart) && (cur_trav <= SdimRange[i].TravEnd))
			trav_hit = 1;
		if(!trav_hit)
			continue;

		if(!SdimRange[i].Valid)
			continue;
		if(Level_Cell_Relation(side, level, SdimRange[i].LiftStart, SdimRange[i].LiftEnd) == 1)
			return 1;
	}
	return 0;
}

/* 지금 Trav 열 St 가 어느 베이든 주행점유로 먹으면 1 */
static INT08U Station_Column_Overlaps_Rack(INT08U side, INT32S cur_trav_pos, INT32S trav_tol)
{
	INT16U i, b;
	INT08U st_side;
	INT32S lo, hi;

	side &= 1;
	for(i = 0; i < Rack.Station_Count; i++)
	{
		st_side = (Rack.st[i].ForkDepth < 0) ? LEFT : RIGHT;
		if(st_side != side)
			continue;
		if(Abs_Diff(Rack.st[i].InPosition.TravPos, cur_trav_pos) > trav_tol)
			continue;

		if(SdimRange[i].Valid)
		{
			lo = SdimRange[i].TravStart;
			hi = SdimRange[i].TravEnd;
		}
		else
		{
			lo = Rack.st[i].InPosition.TravPos;
			hi = lo;
		}

		for(b = 1; b <= Rack.Bay_Count; b++)
		{
			if(Bay_Cell_Relation(side, b, lo, hi) == 1)
				return 1;
		}
	}
	return 0;
}

/* 주행·승강 동시: 점이 어느 베이칸∩레벨칸 안에 있으면 1 (랙 2D) */
static INT08U Abs_In_Rack_2D(INT08U side, INT32S trav_mm, INT32S lift_mm)
{
	INT16U b;
	INT08U lv;
	INT08U bay_hit;

	side &= 1;
	for(b = 1; b <= Rack.Bay_Count; b++)
	{
		if(Bay_Cell_Relation(side, b, trav_mm, trav_mm) != 1)
			continue;
		bay_hit = 1;
		(void)bay_hit;
		for(lv = 1; lv <= Rack.Level_Count; lv++)
		{
			if(Level_Cell_Relation(side, lv, lift_mm, lift_mm) == 1)
				return 1;
		}
	}
	return 0;
}

/* 주행·승강 동시: 점이 St FROM~TO 몸통 안이면 1 */
static INT08U Abs_In_Station_Occupy_Side(INT08U side, INT32S trav_mm, INT32S lift_mm, INT08U* st_no)
{
	INT08U i;

	if(st_no)
		*st_no = 0;
	side &= 1;
	for(i = 0; i < Rack.Station_Count; i++)
	{
		if(!SdimRange[i].Valid)
			continue;
		if(SdimRange[i].Side != side)
			continue;
		if((trav_mm < SdimRange[i].TravStart) || (trav_mm > SdimRange[i].TravEnd))
			continue;
		if((lift_mm < SdimRange[i].LiftStart) || (lift_mm > SdimRange[i].LiftEnd))
			continue;
		if(st_no)
			*st_no = (INT08U)(i + 1);
		return 1;
	}
	return 0;
}

// Sdim + Vexi 스테이션 좌표 -> 점유 구간 계산 (RackSetting_Init 이후, 저장 후에 호출)
static void Sdim_BuildRange(void)
{
	INT08U i;
	INT16U j;

	memset(SdimRange, 0, sizeof(SdimRange));
	if(!Rack.Ready)
		return;

	for(i=0; i<Rack.Station_Count; i++)
	{
		if(Rack.st[i].Type == STATION_NOT_USE)
			continue;
		if((Sdim[i].TravStart == 0) && (Sdim[i].TravEnd == 0) && (Sdim[i].LiftStart == 0) && (Sdim[i].LiftEnd == 0))
			continue;		// 저장된 값 없음 = 점유 없음

		// 두 축 모두 저장돼 있어야 점유로 인정 (한 축만 저장했으면 무시). 시작 == 끝 은 한 점(칸 하나)으로 인정
		if(((Sdim[i].TravStart == 0) && (Sdim[i].TravEnd == 0)) || ((Sdim[i].LiftStart == 0) && (Sdim[i].LiftEnd == 0)))
		{
#if RACKSETTING_LOG
			printf("[RackSetting] WARNING: St%d start/end incomplete (trav %ld~%ld, lift %ld~%ld). Footprint ignored.\r\n",
				i + 1, (long)Sdim[i].TravStart, (long)Sdim[i].TravEnd, (long)Sdim[i].LiftStart, (long)Sdim[i].LiftEnd);
#endif
			continue;
		}

		SdimRange[i].Valid = 1;
		SdimRange[i].Side = (Rack.st[i].ForkDepth < 0) ? LEFT : RIGHT;		// 포크 부호: + 우측, - 좌측
		// 시작/끝 어느 쪽을 먼저 저장했는지와 상관없이 작은 값 ~ 큰 값
		SdimRange[i].TravStart = (Sdim[i].TravStart < Sdim[i].TravEnd) ? Sdim[i].TravStart : Sdim[i].TravEnd;
		SdimRange[i].TravEnd = (Sdim[i].TravStart < Sdim[i].TravEnd) ? Sdim[i].TravEnd : Sdim[i].TravStart;
		SdimRange[i].LiftStart = (Sdim[i].LiftStart < Sdim[i].LiftEnd) ? Sdim[i].LiftStart : Sdim[i].LiftEnd;
		SdimRange[i].LiftEnd = (Sdim[i].LiftStart < Sdim[i].LiftEnd) ? Sdim[i].LiftEnd : Sdim[i].LiftStart;

#if RACKSETTING_LOG
		// 스테이션 구간 끝이 베이 칸 경계에 딱 닿으면 침범으로 보지 않는다 -> 시작/끝 위치를 사람이 다시 확인하도록 경고
		for(j=0; j<Rack.Bay_Count; j++)
		{
			if(Bay_Cell_Relation(SdimRange[i].Side, j + 1, SdimRange[i].TravStart, SdimRange[i].TravEnd) == 2)
			{
				printf("[RackSetting] WARNING: St%d trav range %ld~%ld exactly touches %s Bay%d cell edge (not blocked). Re-check start/end position.\r\n",
					i + 1, (long)SdimRange[i].TravStart, (long)SdimRange[i].TravEnd,
					(SdimRange[i].Side == LEFT) ? "Left" : "Right", j + 1);
			}
		}
		for(j=0; j<Rack.Level_Count; j++)
		{
			if(Level_Cell_Relation(SdimRange[i].Side, j + 1, SdimRange[i].LiftStart, SdimRange[i].LiftEnd) == 2)
			{
				printf("[RackSetting] WARNING: St%d lift range %ld~%ld exactly touches %s Level%d cell edge (not blocked). Re-check start/end position.\r\n",
					i + 1, (long)SdimRange[i].LiftStart, (long)SdimRange[i].LiftEnd,
					(SdimRange[i].Side == LEFT) ? "Left" : "Right", j + 1);
			}
		}
#endif

	}

	LinkView_Rebuild();		// (3) 티칭점·FROM/TO·금지 겹침을 한 뷰로 묶음 (원본 배열/Sdim 은 그대로)
}

// (3) 정렬 티칭 점 + 스테이션 FROM/TO + 금지랙을 "연결 요약"으로만 묶는다.
//   - Alignment / Sdim / Prohibit 저장 형식은 바꾸지 않음 (이중 입력을 강제로 한 표로 합치지 않음)
//   - St5 FROM/TO 가 Bay3~5 를 덮는지, 티칭점이 구간 안인지, 금지와 겹치는지만 미리 계산
static void LinkView_Rebuild(void)
{
	INT08U i;
	INT16U b, lv;
	INT16U bay_cnt, bay_first, bay_last;
	INT16U lv_cnt;
	INT08U lv_first, lv_last;
	INT08U side;
	INT08U hit_pro;

	memset(StLink, 0, sizeof(StLink));
	StLink_Ready = 0;

	if(!Rack.Ready)
		return;

	for(i=0; i<Rack.Station_Count; i++)
	{
		StLink[i].St_No = (INT08U)(i + 1);
		side = (Rack.st[i].ForkDepth < 0) ? LEFT : RIGHT;
		StLink[i].Side = side;
		StLink[i].TeachTrav = Rack.st[i].InPosition.TravPos;
		StLink[i].TeachLift = Rack.st[i].InPosition.LiftPos;
		StLink[i].Ready = 1;

		if(!SdimRange[i].Valid)
			continue;

		StLink[i].HaveOccupy = 1;
		StLink[i].TravLo = SdimRange[i].TravStart;
		StLink[i].TravHi = SdimRange[i].TravEnd;
		StLink[i].LiftLo = SdimRange[i].LiftStart;
		StLink[i].LiftHi = SdimRange[i].LiftEnd;

		if((StLink[i].TeachTrav >= StLink[i].TravLo) && (StLink[i].TeachTrav <= StLink[i].TravHi) &&
		   (StLink[i].TeachLift >= StLink[i].LiftLo) && (StLink[i].TeachLift <= StLink[i].LiftHi))
			StLink[i].TeachInOccupy = 1;

		bay_cnt = 0;
		bay_first = 0;
		bay_last = 0;
		for(b=1; b<=Rack.Bay_Count; b++)
		{
			if(Bay_Cell_Relation(side, b, StLink[i].TravLo, StLink[i].TravHi) != 1)
				continue;
			if(bay_cnt == 0)
				bay_first = b;
			bay_last = b;
			bay_cnt++;
		}
		StLink[i].OccBayCount = bay_cnt;
		StLink[i].OccBayFirst = bay_first;
		StLink[i].OccBayLast = bay_last;

		lv_cnt = 0;
		lv_first = 0;
		lv_last = 0;
		for(lv=1; lv<=Rack.Level_Count; lv++)
		{
			if(Level_Cell_Relation(side, lv, StLink[i].LiftLo, StLink[i].LiftHi) != 1)
				continue;
			if(lv_cnt == 0)
				lv_first = (INT08U)lv;
			lv_last = (INT08U)lv;
			lv_cnt++;
		}
		StLink[i].OccLevelCount = lv_cnt;
		StLink[i].OccLevelFirst = lv_first;
		StLink[i].OccLevelLast = lv_last;

		hit_pro = 0;
		if(RackExt.Ready && (bay_cnt > 0) && (lv_cnt > 0))
		{
			for(b=bay_first; (b <= bay_last) && !hit_pro; b++)
			{
				if(Bay_Cell_Relation(side, b, StLink[i].TravLo, StLink[i].TravHi) != 1)
					continue;
				for(lv=lv_first; lv<=lv_last; lv++)
				{
					if(Level_Cell_Relation(side, lv, StLink[i].LiftLo, StLink[i].LiftHi) != 1)
						continue;
					if(Is_ProhibitRackOnly(side, b, (INT08U)lv))
					{
						hit_pro = 1;
						break;
					}
				}
			}
		}
		StLink[i].ProhibitOverlap = hit_pro;

#if RACKSETTING_LOG
		if(!StLink[i].TeachInOccupy)
		{
			printf("[RackSetting] LINK St%d teach (%ld,%ld) outside occupy %ld~%ld / %ld~%ld\r\n",
				i + 1, (long)StLink[i].TeachTrav, (long)StLink[i].TeachLift,
				(long)StLink[i].TravLo, (long)StLink[i].TravHi,
				(long)StLink[i].LiftLo, (long)StLink[i].LiftHi);
		}
		if(hit_pro)
		{
			printf("[RackSetting] LINK St%d occupy overlaps Prohibit (Bay%u~%u Lv%u~%u)\r\n",
				i + 1, (unsigned)bay_first, (unsigned)bay_last,
				(unsigned)lv_first, (unsigned)lv_last);
		}
#endif
	}

	StLink_Ready = 1;
}

// 이 칸(side, 베이번호, 레벨번호)이 스테이션이 차지한 칸인지 (Is_Prohibited 에서 호출)
static INT08U Is_Station_Blocked(INT08U side, INT16U bay, INT08U level)
{
	INT08U i;

	if(!Rack.Ready)
		return 0;

	side &= 1;
	if((bay == 0) || (bay > Rack.Bay_Count) || (level == 0) || (level > Rack.Level_Count))
		return 0;

	for(i=0; i<Rack.Station_Count; i++)
	{
		if(!SdimRange[i].Valid)
			continue;
		if(SdimRange[i].Side != side)
			continue;
		if(Bay_Cell_Relation(side, bay, SdimRange[i].TravStart, SdimRange[i].TravEnd) != 1)
			continue;		// 베이 칸 폭이 구간과 겹칠 때만 침범 (딱 닿기만 하면 침범 아님)
		if(Level_Cell_Relation(side, level, SdimRange[i].LiftStart, SdimRange[i].LiftEnd) != 1)
			continue;		// 레벨 칸 폭이 구간과 겹칠 때만 침범 (딱 닿기만 하면 침범 아님)
		return 1;
	}
	return 0;
}

// 플래시(RAM 미러 m_ExtSEnv1.Reserved)에서 Sdim 읽기.
//   저장된 적 없음 -> 점유 없음(OK)
//   CRC 불일치     -> 점유 없음 + ERR_CONFIG + 에러 코드 저장 (ERROR1_MCU_PARAM_DATA, 6, 0 : Station CRC 오류와 동일)
static INT08U Sdim_LoadFlash(void)
{
	StDimBlock_t b;
	INT16U crc;

	memset(Sdim, 0, sizeof(Sdim));
	memcpy(&b, m_ExtSEnv1.Reserved, sizeof(StDimBlock_t));

	if(checkFusingString(b.InitCode, (INT08U*)SDIM_INIT_CODE, 4))
		return OK;

	crc = crcInitStrCalc(0x0000, (INT08U*)b.Dim, sizeof(b.Dim));
	if(crc != b.DataCRC)
	{
#if RACKSETTING_LOG
		printf("[RackSetting] Station dim CRC error. DataCRC: 0x%04x CalcCRC: 0x%04x\r\n", b.DataCRC, crc);
#endif
		// 기존 Station 설정 CRC 오류(Station_Config_Init)와 같은 에러 코드로 저장
		save_error_code(ERROR1_MCU_PARAM_DATA, 6, 0);
		return ERR_CONFIG;
	}

	memcpy(Sdim, b.Dim, sizeof(Sdim));
	return OK;
}

// 편집한 값을 플래시에 저장하고 적용 (기존 Set_Station_Config 와 같은 방식: 읽고 -> 고치고 -> 4KB 전체 쓰기)
static void Sdim_Save(void)
{
	StDimBlock_t b;

	ExtFlash_ReadData(EXT_RACK_ENV1_ADDR_START, (INT08U*)&m_ExtSEnv1, sizeof(ExtFlashSEnv1));

	memset(&b, 0, sizeof(b));
	memcpy(b.InitCode, SDIM_INIT_CODE, 4);
	memcpy(b.Dim, SdimEdit, sizeof(b.Dim));
	b.DataCRC = crcInitStrCalc(0x0000, (INT08U*)b.Dim, sizeof(b.Dim));

	if(memcmp(m_ExtSEnv1.Reserved, &b, sizeof(b)))
	{
		memcpy(m_ExtSEnv1.Reserved, &b, sizeof(b));
		ExtFlash_WriteData(EXT_RACK_ENV1_ADDR_START, (INT08U*)&m_ExtSEnv1, sizeof(ExtFlashSEnv1));
#if RACKSETTING_LOG
		printf("[RackSetting] Station dim save to external flash. DataCRC: 0x%04x\r\n", b.DataCRC);
#endif
	}
	else
	{
#if RACKSETTING_LOG
		printf("[RackSetting] Station dim same setting. Do not save in external flash.\r\n");
#endif
	}

	memcpy(Sdim, SdimEdit, sizeof(Sdim));
	Sdim_BuildRange();
}

// 외부 호출: RackSetting_InitAll() 대신 이 함수를 호출 (부팅, 0x95, 0x99 수신 후)
//   Vexi 복사본을 다시 만든 뒤 저장된 점유 값을 읽어 점유 구간을 다시 계산한다.
//   반환값은 RackSetting_InitAll() 결과 (점유 값 읽기 실패는 반환값에 영향 없음, 점유 없음으로 동작)
static void RackSetting_SyncPosSeqInPosRange(void)
{
	INT16U i, j;
	INT08U bay_start_l = 0, bay_end_l = 0, bay_start_r = 0, bay_end_r = 0;
	INT08U lv_start_l = 0, lv_end_l = 0, lv_start_r = 0, lv_end_r = 0;
	INT08U st_cnt;
	INT08U set_cnt = 0;
	INT32S st_trav;

	if(!Rack.Ready)
		return;

	for(i = 0; i < m_pgmEnv.PosSeqCnt_X_Right; i++)
	{
		for(j = 0; j < Rack.Bay_Count; j++)
		{
			if(m_pgmEnv.PosSeq_X_Right[i] == Rack.Bay_Position[RIGHT][j])
			{
				bay_start_r = (INT08U)i;
				break;
			}
		}
		if(bay_start_r != 0)
			break;
	}
	for(i = m_pgmEnv.PosSeqCnt_X_Right; i > 0; i--)
	{
		for(j = Rack.Bay_Count; j > 0; j--)
		{
			if(m_pgmEnv.PosSeq_X_Right[i - 1] == Rack.Bay_Position[RIGHT][j - 1])
			{
				bay_end_r = (INT08U)(i - 1);
				break;
			}
		}
		if(bay_end_r != 0)
			break;
	}
	for(i = 0; i < m_pgmEnv.PosSeqCnt_X_Left; i++)
	{
		for(j = 0; j < Rack.Bay_Count; j++)
		{
			if(m_pgmEnv.PosSeq_X_Left[i] == Rack.Bay_Position[LEFT][j])
			{
				bay_start_l = (INT08U)i;
				break;
			}
		}
		if(bay_start_l != 0)
			break;
	}
	for(i = m_pgmEnv.PosSeqCnt_X_Left; i > 0; i--)
	{
		for(j = Rack.Bay_Count; j > 0; j--)
		{
			if(m_pgmEnv.PosSeq_X_Left[i - 1] == Rack.Bay_Position[LEFT][j - 1])
			{
				bay_end_l = (INT08U)(i - 1);
				break;
			}
		}
		if(bay_end_l != 0)
			break;
	}

	for(i = 0; i < m_pgmEnv.PosSeqCnt_Y_Right; i++)
	{
		for(j = 0; j < Rack.Level_Count; j++)
		{
			if(m_pgmEnv.PosSeq_Y_Right[i] == Rack.Level_Position[RIGHT][j])
			{
				lv_start_r = (INT08U)i;
				break;
			}
		}
		if(lv_start_r != 0)
			break;
	}
	for(i = m_pgmEnv.PosSeqCnt_Y_Right; i > 0; i--)
	{
		for(j = Rack.Level_Count; j > 0; j--)
		{
			if(m_pgmEnv.PosSeq_Y_Right[i - 1] == Rack.Level_Position[RIGHT][j - 1])
			{
				lv_end_r = (INT08U)(i - 1);
				break;
			}
		}
		if(lv_end_r != 0)
			break;
	}
	for(i = 0; i < m_pgmEnv.PosSeqCnt_Y_Left; i++)
	{
		for(j = 0; j < Rack.Level_Count; j++)
		{
			if(m_pgmEnv.PosSeq_Y_Left[i] == Rack.Level_Position[LEFT][j])
			{
				lv_start_l = (INT08U)i;
				break;
			}
		}
		if(lv_start_l != 0)
			break;
	}
	for(i = m_pgmEnv.PosSeqCnt_Y_Left; i > 0; i--)
	{
		for(j = Rack.Level_Count; j > 0; j--)
		{
			if(m_pgmEnv.PosSeq_Y_Left[i - 1] == Rack.Level_Position[LEFT][j - 1])
			{
				lv_end_l = (INT08U)(i - 1);
				break;
			}
		}
		if(lv_end_l != 0)
			break;
	}

	if(bay_start_r) m_pgmEnv.InPos_Start_X_Right = bay_start_r;
	if(bay_end_r) m_pgmEnv.InPos_End_X_Right = bay_end_r;
	if(bay_start_l) m_pgmEnv.InPos_Start_X_Left = bay_start_l;
	if(bay_end_l) m_pgmEnv.InPos_End_X_Left = bay_end_l;
	if(lv_start_r) m_pgmEnv.InPos_Start_Y_Right = lv_start_r;
	if(lv_end_r) m_pgmEnv.InPos_End_Y_Right = lv_end_r;
	if(lv_start_l) m_pgmEnv.InPos_Start_Y_Left = lv_start_l;
	if(lv_end_l) m_pgmEnv.InPos_End_Y_Left = lv_end_l;

	memset((INT08U*)&m_pgmEnv.Station_Point_L[0][0], 0, sizeof(INT08U) * 40);
	memset((INT08U*)&m_pgmEnv.Station_Point_R[0][0], 0, sizeof(INT08U) * 40);
	st_cnt = Rack.Station_Count;
	if(st_cnt > 10) st_cnt = 10;
	for(i = 0; i < st_cnt; i++)
	{
		st_trav = Rack.st[i].InPosition.TravPos;
		if(Rack.st[i].ForkDepth >= 0)
		{
			for(j = 0; j < m_pgmEnv.PosSeqCnt_X_Right; j++)
			{
				if(st_trav == m_pgmEnv.PosSeq_X_Right[j])
				{
					m_pgmEnv.Station_Point_R[i][0] = (INT08U)j;
					m_pgmEnv.Station_Point_R[i][1] = lv_start_r;
					m_pgmEnv.Station_Point_R[i][2] = lv_start_r;
					m_pgmEnv.Station_Point_R[i][3] = (INT08U)(i + 1);
					++set_cnt;
					break;
				}
			}
		}
		else
		{
			for(j = 0; j < m_pgmEnv.PosSeqCnt_X_Left; j++)
			{
				if(st_trav == m_pgmEnv.PosSeq_X_Left[j])
				{
					m_pgmEnv.Station_Point_L[i][0] = (INT08U)j;
					m_pgmEnv.Station_Point_L[i][1] = lv_start_l;
					m_pgmEnv.Station_Point_L[i][2] = lv_start_l;
					m_pgmEnv.Station_Point_L[i][3] = (INT08U)(i + 1);
					++set_cnt;
					break;
				}
			}
		}
	}
	(void)set_cnt;
}

#if TEST_PCE_STATION_SDIM_FORCE		/* 261210_PCE 추가 */
/* 디버그창 4~7번으로 넣던 St FROM/TO 를 플래그로 강제. 플래시 Sdim 무시. */
static void RackSetting_ForceTestStationSdim(void)
{
	/* index 0 = St1 … */
	static const INT32S kTravFrom[3] = { 900, 900, 25100 };
	static const INT32S kTravTo[3]   = { 1050, 1050, 25200 };
	static const INT32S kLiftFrom[3] = { 950, 950, 950 };
	static const INT32S kLiftTo[3]   = { 1000, 1000, 1000 };
	INT08U i;
	INT32S lift_span;

	if(m_ExtSEnv1.StationEnv.TotalUseCnt < 3)
		m_ExtSEnv1.StationEnv.TotalUseCnt = 3;

	for(i = 0; i < 3; i++)
	{
		if(m_ExtSEnv1.StationEnv.StationSet[i].Type == STATION_NOT_USE)
			m_ExtSEnv1.StationEnv.StationSet[i].Type = STATION_IN_OUT_TYPE;

		/* ForkDepth=0 이면 Locate 가 우측만 봄 → 미설정 시 좌측(-) 기본 */
		if(m_ExtSEnv1.StationEnv.StationSet[i].ForkDepth == 0)
			m_ExtSEnv1.StationEnv.StationSet[i].ForkDepth = (INT16S)(-1000);

		/* 티칭점 = FROM~TO 중점 (점만 맞출 때). 구간 인식은 Locate 에서 Sdim 도 봄. */
		m_ExtSEnv1.StationEnv.StationSet[i].InPosition.TravPos =
			(kTravFrom[i] + kTravTo[i]) / 2;
		m_ExtSEnv1.StationEnv.StationSet[i].InPosition.LiftPos =
			(kLiftFrom[i] + kLiftTo[i]) / 2;
		lift_span = (kLiftTo[i] - kLiftFrom[i]) / 2;
		if(lift_span < 0)
			lift_span = -lift_span;
		if(lift_span > 255)
			lift_span = 255;
		m_ExtSEnv1.StationEnv.StationSet[i].LevelUpOffset = (INT08U)lift_span;
		m_ExtSEnv1.StationEnv.StationSet[i].LevelDnOffset = (INT08S)(-(INT08S)lift_span);

		Sdim[i].TravStart = kTravFrom[i];
		Sdim[i].TravEnd = kTravTo[i];
		Sdim[i].LiftStart = kLiftFrom[i];
		Sdim[i].LiftEnd = kLiftTo[i];
		SdimEdit[i] = Sdim[i];
	}

#if RACKSETTING_LOG
	printf("[RackSetting] TEST_PCE_STATION_SDIM_FORCE=1: St1~3 FROM/TO injected (no debug entry).\r\n");
#endif
}
#endif		/* 261210_PCE 추가 TEST_PCE_STATION_SDIM_FORCE */

INT08U RackSetting_InitFull(void)
{
	INT08U r;
	INT08U i;

	Sdim_Mode = 0;

#if TEST_PCE_STATION_SDIM_FORCE		/* 261210_PCE 추가 — Init 전에 StationEnv 최소 보장 */
	RackSetting_ForceTestStationSdim();
#endif

	r = RackSetting_InitAll();

#if TEST_PCE_STATION_SDIM_FORCE		/* 261210_PCE 추가 — 플래시 대신 강제값으로 점유 구간 */
	/* InitAll 이 Rack.st 를 다시 복사하므로 StationSet 반영 후 Sdim 재주입 */
	RackSetting_ForceTestStationSdim();
	if(Rack.Ready)
	{
		Rack.Station_Count = m_ExtSEnv1.StationEnv.TotalUseCnt;
		for(i = 0; (i < 3) && (i < Rack.Station_Count); i++)
			Rack.st[i] = m_ExtSEnv1.StationEnv.StationSet[i];
	}
	Sdim_BuildRange();
#else
	Sdim_LoadFlash();
	Sdim_BuildRange();
#endif
	RackSetting_SyncPosSeqInPosRange();
	return r;
}

// 외부 호출: Vexi Developer 의 1~10번 [제어] 명령(rxFuncControlReq)에서 매번 호출 (사용방법은 위 설명)
//   반환 1 = 이 모듈이 처리한 명령, 0 = 해당 없음 (원래 코드가 그대로 처리)
//   4번 칸은 원래 "모드 비밀번호" 칸이다 (9300 = 위치제어 모드 등). 여기에 1000+스테이션번호를 넣으면 그 스테이션 편집 시작.
//   편집 중에는 5(축) / 6(시작) / 7(끝)번 칸을 이 모듈이 가져간다 (원래 5번 칸은 브레이크 명령 등이라 편집 중에만).
//   4번 칸에 1001~1050 이외의 값(0, 9300 등)을 넣으면 편집이 끝나고 그 값은 원래 코드가 그대로 처리한다.
INT08U RackSetting_FuncCtrl(INT08U index, INT32S value)
{
	INT08U n;
	INT32S lo, hi;

	// 편집 중인데 Setup 모드가 끝났거나 오래 방치됐으면 종료
	if(Sdim_Mode)
	{
		if((!Sdim_Gate()) || (getCalcTimer1ms(Sdim_Timer) > SDIM_TIMEOUT_MS))
		{
			Sdim_Mode = 0;
			Sdim_Axis = SDIM_AXIS_NONE;
			Sdim_StartSet = 0;
			Sdim_UpdateDebugStatus();
		}
	}

	if(index == 4)
	{
		// 1001~1050 : 스테이션 선택 (편집 시작 / 다른 스테이션으로 변경)
		if((value > SDIM_CODE_SELECT) && (value <= (SDIM_CODE_SELECT + MAX_STATION_COUNT)))
		{
			if(!Sdim_Gate())
				return 0;

			n = (INT08U)(value - SDIM_CODE_SELECT);
			if((n > m_ExtSEnv1.StationEnv.TotalUseCnt) ||
			   (m_ExtSEnv1.StationEnv.StationSet[n - 1].Type == STATION_NOT_USE))
			{
#if RACKSETTING_LOG
				printf("[RackSetting] ALARM: St%d is not a Vexi station. Ignored.\r\n", n);
#endif
				return 1;		// Vexi 에 없는 스테이션 : 무시
			}

			if(Sdim_Mode == 0)
				memcpy(SdimEdit, Sdim, sizeof(Sdim));	// 편집 시작 : 현재 적용 값을 복사

			Sdim_Mode = n;
			Sdim_Axis = SDIM_AXIS_NONE;
			Sdim_StartSet = 0;
			Sdim_Timer = m_pgmEnv.timer1ms;
			m_pgmEnv.Enable_Setup_Move_Position = 0;	// 이동 명령으로 동작하지 않게 끔
			Sdim_UpdateDebugStatus();					// 63=St번호, 64=그 St 완료여부
#if RACKSETTING_LOG
			printf("[RackSetting] Station dim edit start. St%d Side=%s\r\n", n,
				(Rack.st[n - 1].ForkDepth < 0) ? "Left" : "Right");
#endif
			return 1;
		}

		// 편집 중 4번 칸에 1001~1050 이외의 값(0, 9300 등) : 편집 종료, 그 값은 원래 코드가 그대로 처리
		if(Sdim_Mode != 0)
		{
			Sdim_Mode = 0;
			Sdim_Axis = SDIM_AXIS_NONE;
			Sdim_StartSet = 0;
			Sdim_UpdateDebugStatus();
#if RACKSETTING_LOG
			printf("[RackSetting] Station dim edit end (idx=4 val=%ld).\r\n", (long)value);
#endif
		}
		return 0;
	}

	// 편집 중 5(축) / 6(시작) / 7(끝)번 칸 : 원래 명령이 아니라 값 입력
	if((Sdim_Mode != 0) && ((index == 5) || (index == 6) || (index == 7)))
	{
		Sdim_Timer = m_pgmEnv.timer1ms;
		m_pgmEnv.Enable_Setup_Move_Position = 0;		// 편집 중에는 어떤 경우에도 이동 명령으로 동작하지 않게
		n = Sdim_Mode - 1;

		if(index == 5)
		{
			Sdim_Axis = SDIM_AXIS_NONE;
			Sdim_StartSet = 0;
			if((value == SDIM_AXIS_TRAV) || (value == SDIM_AXIS_LIFT))
			{
				Sdim_Axis = (INT08U)value;
#if RACKSETTING_LOG
				printf("[RackSetting] St%d axis=%s\r\n", Sdim_Mode, (value == SDIM_AXIS_TRAV) ? "Trav" : "Lift");
#endif
			}
			else if(value == SDIM_AXIS_CLEAR)
			{
				memset(&SdimEdit[n], 0, sizeof(StDim_t));
#if RACKSETTING_LOG
				printf("[RackSetting] St%d footprint cleared.\r\n", Sdim_Mode);
#endif
				Sdim_Save();
				Sdim_UpdateDebugStatus();
			}
			else
			{
#if RACKSETTING_LOG
				printf("[RackSetting] ALARM: idx=5 val=%ld invalid (0=Trav 1=Lift 2=Clear). Ignored.\r\n", (long)value);
#endif
			}
			return 1;
		}

		if(index == 6)
		{
			Sdim_StartSet = 0;
			if((value >= 1) && (value <= SDIM_POS_MAX_MM))
			{
				Sdim_Start = value;
				Sdim_StartSet = 1;
#if RACKSETTING_LOG
				printf("[RackSetting] St%d start=%ld\r\n", Sdim_Mode, (long)value);
#endif
			}
			else
			{
#if RACKSETTING_LOG
				printf("[RackSetting] ALARM: idx=6 start val=%ld invalid (1~%d). Ignored.\r\n", (long)value, SDIM_POS_MAX_MM);
#endif
			}
			return 1;
		}

		// index == 7 : 끝 위치 입력 -> 여기서 한꺼번에 검사하고 저장
		if(Sdim_Axis == SDIM_AXIS_NONE)
		{
#if RACKSETTING_LOG
			printf("[RackSetting] ALARM: St%d axis(idx=5) not entered. End val=%ld ignored.\r\n", Sdim_Mode, (long)value);
#endif
		}
		else if(!Sdim_StartSet)
		{
#if RACKSETTING_LOG
			printf("[RackSetting] ALARM: St%d start(idx=6) missing or invalid. End val=%ld ignored.\r\n", Sdim_Mode, (long)value);
#endif
		}
		else if((value < 1) || (value > SDIM_POS_MAX_MM))
		{
#if RACKSETTING_LOG
			printf("[RackSetting] ALARM: St%d end val=%ld invalid (1~%d). Ignored.\r\n", Sdim_Mode, (long)value, SDIM_POS_MAX_MM);
#endif
		}
		else
		{
			// 시작 == 끝 이면 "한 점"이 속한 칸 하나만 막는다 (칸 하나짜리 스테이션)
			lo = (Sdim_Start < value) ? Sdim_Start : value;
			hi = (Sdim_Start < value) ? value : Sdim_Start;
			if(Sdim_Axis == SDIM_AXIS_TRAV)
			{
				SdimEdit[n].TravStart = lo;
				SdimEdit[n].TravEnd = hi;
			}
			else
			{
				SdimEdit[n].LiftStart = lo;
				SdimEdit[n].LiftEnd = hi;
			}
#if RACKSETTING_LOG
			printf("[RackSetting] St%d %s range %ld~%ld saved.\r\n", Sdim_Mode,
				(Sdim_Axis == SDIM_AXIS_TRAV) ? "Trav" : "Lift", (long)lo, (long)hi);
#endif
			Sdim_Save();
		}

		// 한 번 입력이 끝나면(성공/실패 모두) 축과 시작 값은 지움 -> 다음엔 5번, 6번 칸부터 다시
		Sdim_Axis = SDIM_AXIS_NONE;
		Sdim_StartSet = 0;
		Sdim_UpdateDebugStatus();	/* 주행·승강 둘 다 들어가면 64=1 */
		return 1;
	}

	return 0;
}

// 스테이션 점유 구간 앞/뒤의 정상 베이/레벨 (선행 정위치의 끝 / 후행 정위치의 시작)
//   bay_prev / level_prev : 점유 구간보다 낮은 위치 쪽에서 가장 가까운 베이/레벨 번호 (없으면 0)
//   bay_next / level_next : 점유 구간보다 높은 위치 쪽에서 가장 가까운 베이/레벨 번호 (없으면 0)
// 반환 : 1 = 점유 범위가 설정된 스테이션, 0 = 점유 없음 또는 준비 안 됨
INT08U RackSetting_GetStationSpan(INT08U st_no, INT16U* bay_prev, INT16U* bay_next,
								  INT08U* level_prev, INT08U* level_next)
{
	INT16U i;
	INT08U s;
	INT32S pos;
	INT32S prev_pos, next_pos;
	INT08U have_prev, have_next;
	const SdimRange_t* r;

	*bay_prev = 0;
	*bay_next = 0;
	*level_prev = 0;
	*level_next = 0;

	if(!Rack.Ready || (st_no == 0) || (st_no > Rack.Station_Count))
		return 0;

	r = &SdimRange[st_no - 1];
	if(!r->Valid)
		return 0;

	s = r->Side & 1;

	have_prev = 0;
	have_next = 0;
	prev_pos = 0;
	next_pos = 0;
	for(i=0; i<Rack.Bay_Count; i++)
	{
		pos = Rack.Bay_Position[s][i];
		if(Bay_Cell_Relation(s, i + 1, r->TravStart, r->TravEnd) == 1)
			continue;		// 침범당한 베이는 앞/뒤 후보가 아님
		if(pos < r->TravStart)
		{
			if(!have_prev || (pos > prev_pos))
			{
				have_prev = 1;
				prev_pos = pos;
				*bay_prev = i + 1;
			}
		}
		else
		{
			if(!have_next || (pos < next_pos))
			{
				have_next = 1;
				next_pos = pos;
				*bay_next = i + 1;
			}
		}
	}

	have_prev = 0;
	have_next = 0;
	prev_pos = 0;
	next_pos = 0;
	for(i=0; i<Rack.Level_Count; i++)
	{
		pos = Rack.Level_Position[s][i];
		if(Level_Cell_Relation(s, i + 1, r->LiftStart, r->LiftEnd) == 1)
			continue;		// 침범당한 레벨은 앞/뒤 후보가 아님
		if(pos < r->LiftStart)
		{
			if(!have_prev || (pos > prev_pos))
			{
				have_prev = 1;
				prev_pos = pos;
				*level_prev = (INT08U)(i + 1);
			}
		}
		else
		{
			if(!have_next || (pos < next_pos))
			{
				have_next = 1;
				next_pos = pos;
				*level_next = (INT08U)(i + 1);
			}
		}
	}

	return 1;
}

// 스테이션 점유 범위가 하나라도 적용 중인지 (1 = 있음)
//   Check_Order_Prohibit_Rack / _1 / Check_Task_Prohibit_Rack 이 "금지랙이 0개면 검사 생략" 하기 전에 확인용.
//   준비 안 됨(Rack.Ready == 0) 이거나 입력한 점유 값이 없으면 0 -> 기존 동작 그대로.
INT08U RackSetting_HasStationBlock(void)
{
	INT08U i;

	if(!Rack.Ready)
		return 0;

	for(i=0; i<Rack.Station_Count; i++)
	{
		if(SdimRange[i].Valid)
			return 1;
	}
	return 0;
}

// 포크 작업 칸(행, 베이번호, 레벨번호)이 스테이션이 차지한 칸인지 (1 = 점유 칸, Check_Prohibit_Rack 에서 호출)
//   행 -> 좌우 : 싱글딥 1행 = 좌, 2행 = 우 / 더블딥 1,2행 = 좌, 3,4행 = 우 (기존 금지랙 판정의 Row_ID 규칙과 같음)
//   행이 0 이거나 베이/레벨이 0 이면 0 (판단 불가 -> 기존 동작 그대로)
INT08U RackSetting_IsStationCellRow(INT08U row, INT16U bay, INT08U level)
{
	INT08U first_right_row;

	if((row == 0) || (bay == 0) || (level == 0))
		return 0;

	first_right_row = (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP) ? 2 : 3;

	return Is_Station_Blocked((row >= first_right_row) ? RIGHT : LEFT, bay, level);
}

/// (1)(2)(3)(4) 판정 API — RackSetting.c 만 구현, dev_SRM 호출 배선은 보류
///   1 = 스테이션 FROM/TO · 금지랙 스캔 → 막힘/에러 판정
///   2 = 정위치 비트 (옛 Check_Travel_Hoist_Position_State 와 동일 식, m_St 미기록)
///   3 = 티칭 점 배열 ↔ FROM/TO 연결 뷰 (저장 합치기 아님, LinkView)
///   4 = 포크 진출 (싱글/더블·상/하 공통 + 막힘 스캔). DST/화물 센서는 여기 없음
///---------------------------------------------

// (RS_BLOCK_* / RS_FOUT_* / RackSetting_InPosBits_t 는 dev_SRM.h)

// 이 칸을 점유 FROM/TO 로 덮는 스테이션 번호 (없으면 0)
static INT08U Station_Owning_Cell(INT08U side, INT16U bay, INT08U level)
{
	INT08U i;

	if(!Rack.Ready)
		return 0;

	side &= 1;
	for(i=0; i<Rack.Station_Count; i++)
	{
		if(!SdimRange[i].Valid)
			continue;
		if(SdimRange[i].Side != side)
			continue;
		if(Bay_Cell_Relation(side, bay, SdimRange[i].TravStart, SdimRange[i].TravEnd) != 1)
			continue;
		if(Level_Cell_Relation(side, level, SdimRange[i].LiftStart, SdimRange[i].LiftEnd) != 1)
			continue;
		return (INT08U)(i + 1);
	}
	return 0;
}

//   station_trav_mode 0 = 랙장 판정 전용:
//   station_trav_mode 1 = 스테이션 판정 전용:   (옛 코드와 동일)
static INT08U Axis_Window_Hit(INT32S cur, INT32S target, INT32S tol, INT32S hys,
							  INT08U was_in, INT08U moving, INT08U station_trav_mode)
{
	INT32S lo, hi;

	if(moving) //이동중이면 검사하지 않는다.
		return 0;
	if(was_in) //이미 인포지션 안에 위치하는경우
	{
		if(station_trav_mode)//스테이션인 경우 정위치 판정 상한선 하한선
		{
			hi = target + tol + hys;
			lo = target - tol - hys;
		}
		else//렉장인 경우 정위치 판정 상한선 하한선
		{
			hi = target + tol + hys;
			lo = target - tol - hys;
		} //두개의 함수의 판정기준이 같음에도 나눠놓은 이유는 정위치 판정 포지션 윈도우를 랙장과 스테이션을 구분할 필요가 있는 경우를 대비하기 위함이다.
	}
	else // 인포지션 위치에 존재하지 않는 경우
	{
		hi = target + tol;
		lo = target - tol;
	}
	return ((cur >= lo) && (cur <= hi)) ? 1 : 0;
}

static void Get_InPos_TolHys(INT32S* trav_tol, INT32S* trav_hys, INT32S* lift_tol, INT32S* lift_hys)
{
	*trav_tol = Check_Available_Trav_InPostion_Tolerance() ?
		(INT32S)m_ExtSEnv2.TravDrive.InPos_Tolerance : DEF_TRAV_IN_POS_OFFSET;
	*trav_hys = Check_Available_Trav_InPostion_Hysteresis() ?
		(INT32S)m_ExtSEnv2.TravDrive.InPos_Hysteresis : DEF_TRAV_POS_HYSTERESIS;
	*lift_tol = Check_Available_Lift_InPostion_Tolerance() ?
		(INT32S)m_ExtSEnv2.LiftDrive.InPos_Tolerance : DEF_LIFT_IN_POS_OFFSET;
	*lift_hys = Check_Available_Lift_InPostion_Hysteresis() ?
		(INT32S)m_ExtSEnv2.LiftDrive.InPos_Hysteresis : DEF_LIFT_POS_HYSTERESIS;
}

///---------------------------------------------
/// 1) 금지랙 · 스테이션 FROM/TO 스캔 → 막힘 판정
///---------------------------------------------

// 스테이션 st_no(1-based) 의 FROM/TO (없으면 0)
//   예: St5 TravStart~End 로 베이 점 3,4,5 와 겹침을 밖에서 비교할 때 사용
INT08U RackSetting_GetStationFromTo(INT08U st_no, INT08U* side,
									INT32S* trav_lo, INT32S* trav_hi,
									INT32S* lift_lo, INT32S* lift_hi)
{
	const SdimRange_t* r;

	if(side) *side = 0;
	if(trav_lo) *trav_lo = 0;
	if(trav_hi) *trav_hi = 0;
	if(lift_lo) *lift_lo = 0;
	if(lift_hi) *lift_hi = 0;

	if(!Rack.Ready || (st_no == 0) || (st_no > Rack.Station_Count))
		return 0;

	r = &SdimRange[st_no - 1];
	if(!r->Valid)
		return 0;

	if(side) *side = r->Side;
	if(trav_lo) *trav_lo = r->TravStart;
	if(trav_hi) *trav_hi = r->TravEnd;
	if(lift_lo) *lift_lo = r->LiftStart;
	if(lift_hi) *lift_hi = r->LiftEnd;
	return 1;
}

// 스테이션 FROM/TO 가 침범하는 베이 번호 목록 (1-based). 반환 = 채운 개수
INT16U RackSetting_ScanStationBayOccupy(INT08U st_no, INT16U* out_bays, INT16U max_n)
{
	INT16U n = 0;
	INT16U b;
	const SdimRange_t* r;

	if(!out_bays || (max_n == 0))
		return 0;
	if(!Rack.Ready || (st_no == 0) || (st_no > Rack.Station_Count))
		return 0;

	r = &SdimRange[st_no - 1];
	if(!r->Valid)
		return 0;

	for(b=1; b<=Rack.Bay_Count; b++)
	{
		if(Bay_Cell_Relation(r->Side, b, r->TravStart, r->TravEnd) != 1)
			continue;
		if(n < max_n)
			out_bays[n] = b;
		n++;
		if(n >= max_n)
			break;
	}
	return n;
}

// 스테이션 FROM/TO 가 침범하는 레벨 번호 목록 (1-based)
INT16U RackSetting_ScanStationLevelOccupy(INT08U st_no, INT08U* out_levels, INT16U max_n)
{
	INT16U n = 0;
	INT16U lv;
	const SdimRange_t* r;

	if(!out_levels || (max_n == 0))
		return 0;
	if(!Rack.Ready || (st_no == 0) || (st_no > Rack.Station_Count))
		return 0;

	r = &SdimRange[st_no - 1];
	if(!r->Valid)
		return 0;

	for(lv=1; lv<=Rack.Level_Count; lv++)
	{
		if(Level_Cell_Relation(r->Side, lv, r->LiftStart, r->LiftEnd) != 1)
			continue;
		if(n < max_n)
			out_levels[n] = (INT08U)lv;
		n++;
		if(n >= max_n)
			break;
	}
	return n;
}

// 스테이션 점유 칸 중 Vexi 금지랙과 겹치는 첫 칸 (독립 검사)
//   반환 1 = 겹침 있음 → *hit_bay / *hit_level 에 첫 칸. 0 = 없음
INT08U RackSetting_ScanStationProhibitHit(INT08U st_no, INT16U* hit_bay, INT08U* hit_level)
{
	INT16U b, lv;
	INT08U side;
	const SdimRange_t* r;

	if(hit_bay) *hit_bay = 0;
	if(hit_level) *hit_level = 0;

	if(!Rack.Ready || !RackExt.Ready || (st_no == 0) || (st_no > Rack.Station_Count))
		return 0;

	r = &SdimRange[st_no - 1];
	if(!r->Valid)
		return 0;

	side = r->Side;
	for(b=1; b<=Rack.Bay_Count; b++)
	{
		if(Bay_Cell_Relation(side, b, r->TravStart, r->TravEnd) != 1)
			continue;
		for(lv=1; lv<=Rack.Level_Count; lv++)
		{
			if(Level_Cell_Relation(side, lv, r->LiftStart, r->LiftEnd) != 1)
				continue;
			if(Is_ProhibitRackOnly(side, b, (INT08U)lv))
			{
				if(hit_bay) *hit_bay = b;
				if(hit_level) *hit_level = (INT08U)lv;
#if RACKSETTING_LOG
				printf("[RackSetting] St%d occupy hits Prohibit Bay%u Lv%u\r\n",
					st_no, (unsigned)b, (unsigned)lv);
#endif
				return 1;
			}
		}
	}
	return 0;
}

// 작업 칸 막힘: 금지랙 / 스테이션 점유를 독립적으로 보고 reason 에 기입
//   반환 1 = 막힘(에러 대상), 0 = 통과
INT08U RackSetting_JudgeCellBlocked(INT08U side, INT16U bay, INT08U level, INT08U* reason)
{
	if(reason) *reason = RS_BLOCK_NONE;

	if(!Rack.Ready || (bay == 0) || (level == 0))
		return 0;

	side &= 1;

	if(Is_ProhibitRackOnly(side, bay, level))
	{
		if(reason) *reason = RS_BLOCK_PROHIBIT;
		return 1;
	}
	if(Is_Station_Blocked(side, bay, level))
	{
		if(reason) *reason = RS_BLOCK_STATION;
		return 1;
	}
	return 0;
}

///---------------------------------------------
/// 3) 티칭 점 ↔ FROM/TO 연결 (한 뷰로 조회만, 원본 데이터는 분리 유지)
///---------------------------------------------

// Init/Sdim 갱신 때 만든 연결 요약 복사. 반환 1 = out 채움
INT08U RackSetting_GetStationLink(INT08U st_no, RackSetting_StLink_t* out)
{
	if(!out)
		return 0;
	memset(out, 0, sizeof(*out));
	if(!StLink_Ready || (st_no == 0) || (st_no > Rack.Station_Count))
		return 0;
	*out = StLink[st_no - 1];
	return out->Ready;
}

// 절대위치(mm)가 어느 스테이션 FROM/TO 안인지. 반환 1 = 안, *st_no 에 번호
INT08U RackSetting_AbsInStationOccupy(INT08U side, INT32S trav_mm, INT32S lift_mm, INT08U* st_no)
{
	INT08U i;

	if(st_no) *st_no = 0;
	if(!Rack.Ready)
		return 0;

	side &= 1;
	for(i=0; i<Rack.Station_Count; i++)
	{
		if(!SdimRange[i].Valid)
			continue;
		if(SdimRange[i].Side != side)
			continue;
		if((trav_mm < SdimRange[i].TravStart) || (trav_mm > SdimRange[i].TravEnd))
			continue;
		if((lift_mm < SdimRange[i].LiftStart) || (lift_mm > SdimRange[i].LiftEnd))
			continue;
		if(st_no) *st_no = (INT08U)(i + 1);
		return 1;
	}
	return 0;
}

// 티칭 베이 번호가 어느 스테이션 주행 FROM/TO 칸에 덮이는지 (레벨 무시). 반환 1 = 덮임
INT08U RackSetting_BayCoveredByStation(INT08U side, INT16U bay_no, INT08U* st_no)
{
	INT08U i;

	if(st_no) *st_no = 0;
	if(!Rack.Ready || (bay_no == 0) || (bay_no > Rack.Bay_Count))
		return 0;

	side &= 1;
	for(i=0; i<Rack.Station_Count; i++)
	{
		if(!SdimRange[i].Valid)
			continue;
		if(SdimRange[i].Side != side)
			continue;
		if(Bay_Cell_Relation(side, bay_no, SdimRange[i].TravStart, SdimRange[i].TravEnd) != 1)
			continue;
		if(st_no) *st_no = (INT08U)(i + 1);
		return 1;
	}
	return 0;
}

///---------------------------------------------
/// 2) 정위치 비트 — 옛 기준과 동일 (목표 ±tol / 이미 안이면 ±tol+hys). m_St 에 안 씀
///---------------------------------------------

// st_no>0 : 스테이션 정위치 / st_no==0 : 랙 칸(bay/level 1-based)
// prev : 직전 비트(히스테리시스). NULL 이면 전부 0으로 본다
// 반환 1 = out 채움, 0 = 인자/준비 실패
// 인포지션 판정함수
static INT08U RackSetting_JudgeInPosition(INT08U st_no, INT16U bay_no, INT08U level_no,
								   INT32S cur_trav, INT32S cur_lift,
								   INT08U trav_moving, INT08U lift_moving,
								   const RackSetting_InPosBits_t* prev,
								   RackSetting_InPosBits_t* out)
{
	INT32S trav_tol, trav_hys, lift_tol, lift_hys;
	INT32S trav_com, lift_up, lift_dn;
	RackSetting_InPosBits_t p; //렉세팅 인포지션 비트 포인터 선언
	CellOffsetSTR off;
	INT08U st_left;

	if(!out)
		return 0;

	memset(out, 0, sizeof(*out));
	if(!Rack.Ready)
		return 0;

	if(prev) //prev가 null이 아니면, p에 복사.
		p = *prev;
	else
		memset(&p, 0, sizeof(p));

	Get_InPos_TolHys(&trav_tol, &trav_hys, &lift_tol, &lift_hys); //톨러런스 히스테리 시스값을 받아서 복사

	if(st_no > 0) //스테이션 넘버가 0보다 크면, 스테이션 번호가 0인곳은 렉장으로 간주한다.
	{
		if(st_no > Rack.Station_Count)
			return 0;

		st_left = (Rack.st[st_no - 1].ForkDepth < 0) ? 1 : 0; //스테이션 좌측인 경우 1 우측인 경우 0
		trav_com = Rack.st[st_no - 1].InPosition.TravPos; //Vexi에 저장한 주행 정위치 값
		lift_up = Rack.st[st_no - 1].InPosition.LiftPos + (INT32S)Rack.st[st_no - 1].LevelUpOffset; //승강 상위치 = VEXI 설정 승강 정위치값 + VEXI 설정 상승 정위치 offset
		lift_dn = Rack.st[st_no - 1].InPosition.LiftPos + (INT32S)Rack.st[st_no - 1].LevelDnOffset; //승강 하위치 = VEXI 설정 승강 정위치값 + VEXI 설정 하강 정위치 offset
		//기존 펌웨어와 다르게 승강 상한 하한값에 대한 정의는 Axis_Window_Hit 함수로 실행시점에 만든다.

		if(st_left) // H.P 기준 좌측 스테이션인 경우
		{
			out->Trav_Left = Axis_Window_Hit(cur_trav, trav_com, trav_tol, trav_hys,
											 (INT08U)(p.Trav_Left || p.Trav_Right), trav_moving, 1);
			out->Trav_Right = 0;
			out->LiftUp_Left = Axis_Window_Hit(cur_lift, lift_up, lift_tol, lift_hys, p.LiftUp_Left, lift_moving, 0);
			out->LiftDown_Left = Axis_Window_Hit(cur_lift, lift_dn, lift_tol, lift_hys, p.LiftDown_Left, lift_moving, 0);
			if(out->LiftUp_Left)
				out->LiftDown_Left = 0;
			else if(out->LiftDown_Left)
				out->LiftUp_Left = 0;
			out->LiftUp_Right = 0;
			out->LiftDown_Right = 0;
		}
		else // H.P 기준 우측 스테이션인 경우
		{
			out->Trav_Right = Axis_Window_Hit(cur_trav, trav_com, trav_tol, trav_hys,
											  (INT08U)(p.Trav_Left || p.Trav_Right), trav_moving, 1);
			out->Trav_Left = 0;
			out->LiftUp_Right = Axis_Window_Hit(cur_lift, lift_up, lift_tol, lift_hys, p.LiftUp_Right, lift_moving, 0);
			out->LiftDown_Right = Axis_Window_Hit(cur_lift, lift_dn, lift_tol, lift_hys, p.LiftDown_Right, lift_moving, 0);
			if(out->LiftUp_Right)
				out->LiftDown_Right = 0;
			else if(out->LiftDown_Right)
				out->LiftUp_Right = 0;
			out->LiftUp_Left = 0;
			out->LiftDown_Left = 0;
		}
		return 1;
	}

	// 랙 칸
	if((bay_no == 0) || (level_no == 0) || (bay_no > Rack.Bay_Count) || (level_no > Rack.Level_Count))
		return 0;

	memset(&off, 0, sizeof(off));
	Read_CellOffset_Bay_Lv((INT08U)bay_no, level_no, &off);
	if(((off.Bay_No + 1) != bay_no) && ((off.Lv_No + 1) != level_no))
	{
		off.Trav_Left = 0;
		off.Trav_Right = 0;
		off.Lift_Left = 0;
		off.Lift_Right = 0;
	}

	trav_com = Rack.Bay_Position[LEFT][bay_no - 1] + off.Trav_Left;
	out->Trav_Left = Axis_Window_Hit(cur_trav, trav_com, trav_tol, trav_hys, p.Trav_Left, trav_moving, 0);

	trav_com = Rack.Bay_Position[RIGHT][bay_no - 1] + off.Trav_Right;
	out->Trav_Right = Axis_Window_Hit(cur_trav, trav_com, trav_tol, trav_hys, p.Trav_Right, trav_moving, 0);

	lift_up = Rack.Level_Position[LEFT][level_no - 1] + (INT32S)m_ExtSEnv2.LiftDrive.LevelUpOffset + off.Lift_Left;
	lift_dn = Rack.Level_Position[LEFT][level_no - 1] + (INT32S)m_ExtSEnv2.LiftDrive.LevelDnOffset + off.Lift_Left;
	out->LiftUp_Left = Axis_Window_Hit(cur_lift, lift_up, lift_tol, lift_hys, p.LiftUp_Left, lift_moving, 0);
	if(out->LiftUp_Left)
		out->LiftDown_Left = 0;
	else
		out->LiftDown_Left = Axis_Window_Hit(cur_lift, lift_dn, lift_tol, lift_hys, p.LiftDown_Left, lift_moving, 0);

	lift_up = Rack.Level_Position[RIGHT][level_no - 1] + (INT32S)m_ExtSEnv2.LiftDrive.LevelUpOffset + off.Lift_Right;
	lift_dn = Rack.Level_Position[RIGHT][level_no - 1] + (INT32S)m_ExtSEnv2.LiftDrive.LevelDnOffset + off.Lift_Right;
	out->LiftUp_Right = Axis_Window_Hit(cur_lift, lift_up, lift_tol, lift_hys, p.LiftUp_Right, lift_moving, 0);
	if(out->LiftUp_Right)
		out->LiftDown_Right = 0;
	else
		out->LiftDown_Right = Axis_Window_Hit(cur_lift, lift_dn, lift_tol, lift_hys, p.LiftDown_Right, lift_moving, 0);

	return 1;
}

///---------------------------------------------
/// 4) 포크 진출 인가 (데이터 판정만). DST/화물/끝단 센서는 호출 쪽에서
///---------------------------------------------

// dir_left=1 좌진출 / lift_is_up=1 상위치 작업
// work_st_no>0 이면 스테이션 작업(자기 점유 칸은 막힘으로 안 봄)
// forbid_left_at_station=1 이면 스테이션에서 좌진출 금지 (옛 몰드 2호기 옵션)
// 반환 1 = 진출 가능, 0 = 불가 (*reason_code = RS_FOUT_*)
static INT08U RackSetting_CanForkOut(INT08U dir_left, INT08U lift_is_up,
							  INT08U work_st_no, INT16U work_bay, INT08U work_level,
							  const RackSetting_InPosBits_t* inpos,
							  INT08U forbid_left_at_station,
							  INT08U* reason_code)
{
	INT08U side;
	INT08U reason;
	INT08U owner;
	INT08U trav_ok, lift_ok;

	if(reason_code) *reason_code = RS_FOUT_OK;

	if(!Rack.Ready)
	{
		if(reason_code) *reason_code = RS_FOUT_NOT_READY;
		return 0;
	}
	if(!inpos)
	{
		if(reason_code) *reason_code = RS_FOUT_BAD_ARG;
		return 0;
	}

	if(work_st_no > 0)
	{
		if(work_st_no > Rack.Station_Count)
		{
			if(reason_code) *reason_code = RS_FOUT_BAD_ARG;
			return 0;
		}
		if(forbid_left_at_station && dir_left)
		{
			if(reason_code) *reason_code = RS_FOUT_DIR_FORBIDDEN;
			return 0;
		}
		side = (Rack.st[work_st_no - 1].ForkDepth < 0) ? LEFT : RIGHT;
	}
	else
	{
		side = dir_left ? LEFT : RIGHT;
	}

	if(dir_left)
	{
		trav_ok = inpos->Trav_Left;
		lift_ok = lift_is_up ? inpos->LiftUp_Left : inpos->LiftDown_Left;
	}
	else
	{
		trav_ok = inpos->Trav_Right;
		lift_ok = lift_is_up ? inpos->LiftUp_Right : inpos->LiftDown_Right;
	}

	if(!trav_ok || !lift_ok)
	{
		if(reason_code) *reason_code = RS_FOUT_NOT_INPOS;
		return 0;
	}

	// 랙 칸 작업: 금지랙 / 타 스테이션 점유면 불가. 자기 스테이션 점유는 허용
	if((work_bay != 0) && (work_level != 0))
	{
		if(RackSetting_JudgeCellBlocked(side, work_bay, work_level, &reason))
		{
			if(reason == RS_BLOCK_STATION)
			{
				owner = Station_Owning_Cell(side, work_bay, work_level);
				if((work_st_no != 0) && (owner == work_st_no))
					;		// 자기 스테이션 점유 → 통과
				else
				{
					if(reason_code) *reason_code = RS_FOUT_CELL_BLOCKED;
					return 0;
				}
			}
			else
			{
				if(reason_code) *reason_code = RS_FOUT_CELL_BLOCKED;
				return 0;
			}
		}
	}

	// 스테이션 작업: 점유∩금지 (연결 뷰가 있으면 그걸 쓰고, 없으면 즉시 스캔)
	if(work_st_no > 0)
	{
		if(StLink_Ready && StLink[work_st_no - 1].Ready && StLink[work_st_no - 1].HaveOccupy)
		{
			if(StLink[work_st_no - 1].ProhibitOverlap)
			{
				if(reason_code) *reason_code = RS_FOUT_CELL_BLOCKED;
				return 0;
			}
		}
		else if(RackSetting_ScanStationProhibitHit(work_st_no, 0, 0))
		{
			if(reason_code) *reason_code = RS_FOUT_CELL_BLOCKED;
			return 0;
		}
	}

	(void)RackExt.Fork_Type;	// 싱글/더블은 행·금지 규칙(Is_ProhibitRackOnly)과 inpos 좌우로 이미 반영
	if(reason_code) *reason_code = RS_FOUT_OK;
	return 1;
}

///---------------------------------------------
/// //261209_PCE 추가 — TEST=1 운용: 정위치 비트 적용 + 포크 진출(데이터+센서+정책플래그)
///   본문(dev_SRM)은 아래 함수만 호출한다.
///---------------------------------------------

// (RS_FOUT_SENSOR / RS_FOUT_PROHIBIT_CELL 은 dev_SRM.h)

// GT / 몰드 등 — Site_No 복붙 함수 대신 플래그
static void RackSetting_GetForkPolicy(INT08U* deep_dst_relax, INT08U* forbid_left_at_station)
{
	*deep_dst_relax = 0;
	*forbid_left_at_station = 0;

	if((m_ExtSEnv.mDevice.ProjectID.Group_ID == HANKOOK_TIRE_TP2_PCR_GT_LOT1) ||
	   (m_ExtSEnv.mDevice.ProjectID.Group_ID == HANKOOK_TIRE_TP2_PCR_GT_LOT2) ||
	   (m_ExtSEnv.mDevice.ProjectID.Group_ID == HANKOOK_TIRE_TP2_PCR_GT_LOT3) ||
	   (m_ExtSEnv.mDevice.ProjectID.Group_ID == HANKOOK_TIRE_TP2_PCR_GT_LOT4))
	{
		*deep_dst_relax = 1;		// 옛 Enable_State_1
	}

	if((m_ExtSEnv.mDevice.ProjectID.Group_ID == HANKOOK_TIRE_TP2_PCR_MOLD) &&
	   (m_ExtSEnv.mDevice.ProjectID.Device_ID == 2))
	{
		*forbid_left_at_station = 1;	// 옛 Enable_State_2
	}
}

static void RackSetting_ApplyHomeMaintBits(void)
{
	INT32S trav_cur = m_St.Inv_St[INV_TRAVEL].Current_Pos;
	INT32S lift_cur = m_St.Inv_St[INV_HOIST].Current_Pos;
	INT32S t_hi, t_lo, l_hi, l_lo;

	t_hi = m_ExtSEnv2.TravDrive.Maintenance_Pos + m_ExtSEnv2.TravDrive.InPos_Tolerance;
	t_lo = m_ExtSEnv2.TravDrive.Maintenance_Pos - m_ExtSEnv2.TravDrive.InPos_Tolerance;
	l_hi = m_ExtSEnv2.LiftDrive.Maintenance_Pos + m_ExtSEnv2.LiftDrive.InPos_Tolerance;
	l_lo = m_ExtSEnv2.LiftDrive.Maintenance_Pos - m_ExtSEnv2.LiftDrive.InPos_Tolerance;

	if((trav_cur >= t_lo) && (trav_cur <= t_hi) && (lift_cur >= l_lo) && (lift_cur <= l_hi))
		m_St.SRM_Status2.Bit.MaintanencePos = 1;
	else
		m_St.SRM_Status2.Bit.MaintanencePos = 0;

	if(m_St.PosFork1.Position1.Bit.Trav_Left || m_St.PosFork1.Position1.Bit.Trav_Right)
		m_St.Inv_St[INV_TRAVEL].Status1.InPosition = 1;
	else
		m_St.Inv_St[INV_TRAVEL].Status1.InPosition = 0;

	if(m_St.PosFork1.Position1.Bit.LiftUp_Left || m_St.PosFork1.Position1.Bit.LiftDown_Left ||
	   m_St.PosFork1.Position1.Bit.LiftUp_Right || m_St.PosFork1.Position1.Bit.LiftDown_Right)
		m_St.Inv_St[INV_HOIST].Status1.InPosition = 1;
	else
		m_St.Inv_St[INV_HOIST].Status1.InPosition = 0;

	m_St.SRM_Status2.Bit.HomePos = 0;
	if((m_ExtSEnv2.TravDrive.Home_Pos_StationNo == 0) && (m_ExtSEnv2.TravDrive.Home_Pos_BayNo == 0))
	{
		if(m_St.PosFork1.St_No == 1)
		{
			if((m_St.PosFork1.Position1.Bit.Trav_Left || m_St.PosFork1.Position1.Bit.Trav_Right) &&
			   (m_St.PosFork1.Position1.Bit.LiftDown_Left || m_St.PosFork1.Position1.Bit.LiftUp_Left ||
				m_St.PosFork1.Position1.Bit.LiftDown_Right || m_St.PosFork1.Position1.Bit.LiftUp_Right))
				m_St.SRM_Status2.Bit.HomePos = 1;
		}
	}
	else if((m_ExtSEnv2.TravDrive.Home_Pos_StationNo != 0) && (m_ExtSEnv2.TravDrive.Home_Pos_BayNo == 0))
	{
		if(m_St.PosFork1.St_No == m_ExtSEnv2.TravDrive.Home_Pos_StationNo)
		{
			if((m_St.PosFork1.Position1.Bit.Trav_Left || m_St.PosFork1.Position1.Bit.Trav_Right) &&
			   (m_St.PosFork1.Position1.Bit.LiftDown_Left || m_St.PosFork1.Position1.Bit.LiftUp_Left ||
				m_St.PosFork1.Position1.Bit.LiftDown_Right || m_St.PosFork1.Position1.Bit.LiftUp_Right))
				m_St.SRM_Status2.Bit.HomePos = 1;
		}
	}
	else
	{
		if((m_St.PosFork1.Level_No == 1) &&
		   (m_St.PosFork1.Bay_No == m_ExtSEnv2.TravDrive.Home_Pos_BayNo))
		{
			if((m_St.PosFork1.Position1.Bit.Trav_Left || m_St.PosFork1.Position1.Bit.Trav_Right) &&
			   (m_St.PosFork1.Position1.Bit.LiftDown_Left || m_St.PosFork1.Position1.Bit.LiftUp_Left ||
				m_St.PosFork1.Position1.Bit.LiftDown_Right || m_St.PosFork1.Position1.Bit.LiftUp_Right))
				m_St.SRM_Status2.Bit.HomePos = 1;
		}
	}
}

// //261209_PCE 추가 — JudgeInPosition 결과로 m_St 정위치 비트 기록 (옛 Travel_Hoist 비트부 대체)
void RackSetting_ApplyInPositionBits(void)
{
	RackSetting_InPosBits_t prev, out;
	INT08U st;
	INT16U bay;
	INT08U lv;

	st = m_St.PosFork1.St_No;
	bay = m_St.PosFork1.Bay_No;
	lv = m_St.PosFork1.Level_No;

	prev.Trav_Left = m_St.PosFork1.Position1.Bit.Trav_Left ? 1 : 0;
	prev.Trav_Right = m_St.PosFork1.Position1.Bit.Trav_Right ? 1 : 0;
	prev.LiftUp_Left = m_St.PosFork1.Position1.Bit.LiftUp_Left ? 1 : 0;
	prev.LiftDown_Left = m_St.PosFork1.Position1.Bit.LiftDown_Left ? 1 : 0;
	prev.LiftUp_Right = m_St.PosFork1.Position1.Bit.LiftUp_Right ? 1 : 0;
	prev.LiftDown_Right = m_St.PosFork1.Position1.Bit.LiftDown_Right ? 1 : 0;

	if((st == 0) && ((bay == 0) || (lv == 0)))
		memset(&out, 0, sizeof(out));
	else if(!RackSetting_JudgeInPosition(st, bay, lv,
			m_St.Inv_St[INV_TRAVEL].Current_Pos,
			m_St.Inv_St[INV_HOIST].Current_Pos,
			m_St.Inv_St[INV_TRAVEL].Status1.MoveFlag ? 1 : 0,
			m_St.Inv_St[INV_HOIST].Status1.MoveFlag ? 1 : 0,
			&prev, &out))
		memset(&out, 0, sizeof(out));

	m_St.PosFork1.Position1.Bit.Trav_Left = out.Trav_Left ? 1 : 0;
	m_St.PosFork1.Position1.Bit.Trav_Right = out.Trav_Right ? 1 : 0;
	m_St.PosFork1.Position1.Bit.LiftUp_Left = out.LiftUp_Left ? 1 : 0;
	m_St.PosFork1.Position1.Bit.LiftDown_Left = out.LiftDown_Left ? 1 : 0;
	m_St.PosFork1.Position1.Bit.LiftUp_Right = out.LiftUp_Right ? 1 : 0;
	m_St.PosFork1.Position1.Bit.LiftDown_Right = out.LiftDown_Right ? 1 : 0;

	RackSetting_ApplyHomeMaintBits();
}

static INT08U RackSetting_StationMmHit(INT08U st_idx, INT08U* lift_up_out)
{
	INT32S trav_hi, trav_lo, lift_hi, lift_lo;
	INT32S lift_up_hi, lift_up_lo, lift_dn_hi, lift_dn_lo;
	INT32S trav_cur = m_St.Inv_St[INV_TRAVEL].Current_Pos;
	INT32S lift_cur = m_St.Inv_St[INV_HOIST].Current_Pos;
	INT32S trav_tol, trav_hys, lift_tol, lift_hys;

	if(st_idx >= Rack.Station_Count)
		return 0;

	Get_InPos_TolHys(&trav_tol, &trav_hys, &lift_tol, &lift_hys);

	trav_hi = Rack.st[st_idx].InPosition.TravPos + trav_tol + trav_hys;
	trav_lo = Rack.st[st_idx].InPosition.TravPos - trav_tol - trav_hys;
	if((trav_cur > trav_hi) || (trav_cur < trav_lo))
		return 0;

	lift_hi = Rack.st[st_idx].InPosition.LiftPos + lift_tol + lift_hys;
	lift_lo = Rack.st[st_idx].InPosition.LiftPos - lift_tol - lift_hys;
	lift_up_hi = lift_hi + (INT32S)Rack.st[st_idx].LevelUpOffset;
	lift_up_lo = lift_lo + (INT32S)Rack.st[st_idx].LevelUpOffset;
	lift_dn_hi = lift_hi + (INT32S)Rack.st[st_idx].LevelDnOffset;
	lift_dn_lo = lift_lo + (INT32S)Rack.st[st_idx].LevelDnOffset;

	if((lift_cur <= lift_up_hi) && (lift_cur >= lift_up_lo))
	{
		if(lift_up_out) *lift_up_out = 1;
		return 1;
	}
	if((lift_cur <= lift_dn_hi) && (lift_cur >= lift_dn_lo))
	{
		if(lift_up_out) *lift_up_out = 0;
		return 1;
	}
	return 0;
}

static INT08U RackSetting_CheckProhibitSide(INT08U dir_left, INT16U bay, INT08U lv, INT08U st,
										   INT08U* imp, INT08U* result_code)
{
	CellPosSTR cell;
	INT08U row;

	if(m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP)
		row = dir_left ? 1 : 2;
	else if(dir_left)
	{
		if(m_St.PosFork1.Position2.Bit.ForkCenter) row = 2;
		else if(m_St.PosFork1.Position2.Bit.ForkLeft1) row = 1;
		else row = m_St.PosFork1.Row_ID ? m_St.PosFork1.Row_ID : 1;
	}
	else
	{
		if(m_St.PosFork1.Position2.Bit.ForkCenter) row = 3;
		else if(m_St.PosFork1.Position2.Bit.ForkRight1) row = 4;
		else row = m_St.PosFork1.Row_ID ? m_St.PosFork1.Row_ID : 2;
	}

	memset(&cell, 0, sizeof(cell));
	cell.Station = st;
	cell.Bay_ID = bay;
	cell.Level_ID = lv;
	cell.Row_ID = row;
	if(Check_Prohibit_Rack(&cell))
	{
		if(imp) *imp = FOUT_IMPOSSIBLE_REASON_11;
		if(result_code) *result_code = 20;
		return 1;
	}
	return 0;
}

// 센서층: 1=진출가능, 0=불가. *imp = FOUT_IMPOSSIBLE_REASON_*
static INT08U RackSetting_SensorForkOk(INT08U dir_left, INT08U lift_is_up,
									   INT08U deep_dst_relax, INT08U* imp, INT08U* result_code)
{
	INT08U st = m_St.PosFork1.St_No;
	INT08U single = (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP) ? 1 : 0;
	INT08S posno = m_St.PosFork1.Fork_PosNo;

	if(imp) *imp = FOUT_IMPOSSIBLE_REASON_NONE;
	if(result_code) *result_code = 0;

	if(dir_left)
	{
		if(m_St.PosFork1.Position2.Bit.ForkLeft3)
		{
			if(imp) *imp = FOUT_IMPOSSIBLE_REASON_8;
			if(result_code) *result_code = (st > 0) ? 1 : 13;
			return 0;
		}
	}
	else
	{
		if(m_St.PosFork1.Position2.Bit.ForkRight3)
		{
			if(imp) *imp = FOUT_IMPOSSIBLE_REASON_9;
			if(result_code) *result_code = (st > 0) ? 1 : 13;
			return 0;
		}
	}

	if(deep_dst_relax && lift_is_up)
	{
		if(dir_left && (posno == (INT08S)(-1)))
		{
			if(result_code) *result_code = 50;
			return 1;
		}
		if((!dir_left) && (posno == (INT08S)1))
		{
			if(result_code) *result_code = 51;
			return 1;
		}
	}

	if(st > 0)
	{
		if(!lift_is_up)
		{
			if(m_St.Inv_St[INV_FORK_1].Status1.GoodsFlag_Or_MoveHome)
			{
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_3;
				if(result_code) *result_code = 8;
				return 0;
			}
			if(result_code) *result_code = 9;
			return 1;
		}

		if(Check_St_ForkOut_DSTx_1((INT08U)(st - 1)) == 0)
		{
			if(result_code) *result_code = 2;
			return 1;
		}

		if(!m_St.PosFork1.Position2.Bit.ForkCenter)
		{
			if(result_code) *result_code = 2;
			return 1;
		}

		if(dir_left)
		{
			if(single)
			{
				if(Get_DI_State(IN_DSTL1))
				{
					if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
					if(result_code) *result_code = 3;
					return 0;
				}
				if(Get_DI_State(IN_DSTLe1))
				{
					if(imp) *imp = FOUT_IMPOSSIBLE_REASON_5;
					if(result_code) *result_code = 4;
					return 0;
				}
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
				if(result_code) *result_code = 5;
				return 0;
			}
			if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
			if(result_code) *result_code = 6;
			return 0;
		}

		if(single)
		{
			if(Get_DI_State(IN_DSTR1))
			{
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
				if(result_code) *result_code = 3;
				return 0;
			}
			if(Get_DI_State(IN_DSTRe1))
			{
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_5;
				if(result_code) *result_code = 4;
				return 0;
			}
			if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
			if(result_code) *result_code = 5;
			return 0;
		}
		if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
		if(result_code) *result_code = 6;
		return 0;
	}

	if(!lift_is_up)
	{
		if(!single)
		{
			if(dir_left)
			{
				if(posno == 0)
				{
					if(m_St.Inv_St[INV_FORK_1].Status1.GoodsFlag_Or_MoveHome)
					{
						if(imp) *imp = FOUT_IMPOSSIBLE_REASON_3;
						if(result_code) *result_code = 30;
						return 0;
					}
					if(result_code) *result_code = 31;
					return 1;
				}
				if(posno == (INT08S)(-1))
				{
					if(m_St.PosFork1.Position2.Bit.ForkLeft1)
					{
						if(m_ExtSEnv2.ForkDrive.ForkPosDepth.mFEL == 0)
						{
							if(imp) *imp = FOUT_IMPOSSIBLE_REASON_8;
							if(result_code) *result_code = 32;
							return 0;
						}
						if(Get_DI_State(IN_ODSTL1))
						{
							if(imp) *imp = FOUT_IMPOSSIBLE_REASON_7;
							if(result_code) *result_code = 33;
							return 0;
						}
					}
					if(result_code) *result_code = 34;
					return 1;
				}
				if(posno == (INT08S)(-2))
				{
					if(m_St.PosFork1.Position2.Bit.ForkLeft3)
					{
						if(imp) *imp = FOUT_IMPOSSIBLE_REASON_8;
						if(result_code) *result_code = 36;
						return 0;
					}
					if(result_code) *result_code = 37;
					return 1;
				}
			}
			else
			{
				if(posno == 0)
				{
					if(m_St.Inv_St[INV_FORK_1].Status1.GoodsFlag_Or_MoveHome)
					{
						if(imp) *imp = FOUT_IMPOSSIBLE_REASON_3;
						if(result_code) *result_code = 30;
						return 0;
					}
					if(result_code) *result_code = 31;
					return 1;
				}
				if(posno == (INT08S)1)
				{
					if(m_St.PosFork1.Position2.Bit.ForkRight1)
					{
						if(m_ExtSEnv2.ForkDrive.ForkPosDepth.mFER == 0)
						{
							if(imp) *imp = FOUT_IMPOSSIBLE_REASON_9;
							if(result_code) *result_code = 32;
							return 0;
						}
						if(Get_DI_State(IN_ODSTR1))
						{
							if(imp) *imp = FOUT_IMPOSSIBLE_REASON_7;
							if(result_code) *result_code = 33;
							return 0;
						}
					}
					if(result_code) *result_code = 34;
					return 1;
				}
				if(posno == (INT08S)2)
				{
					if(m_St.PosFork1.Position2.Bit.ForkRight3)
					{
						if(imp) *imp = FOUT_IMPOSSIBLE_REASON_9;
						if(result_code) *result_code = 36;
						return 0;
					}
					if(result_code) *result_code = 37;
					return 1;
				}
			}
		}
		if(m_St.Inv_St[INV_FORK_1].Status1.GoodsFlag_Or_MoveHome)
		{
			if(imp) *imp = FOUT_IMPOSSIBLE_REASON_3;
			if(result_code) *result_code = 16;
			return 0;
		}
		if(result_code) *result_code = 17;
		return 1;
	}

	if(single)
	{
		if(dir_left)
		{
			if(Check_DSTx_Sensor(POS_FORK_1, FORK_MOVE_LEFT))
			{
				if(m_St.PosFork1.Position2.Bit.ForkCenter)
				{
					if(Get_DI_State(IN_DSTL1))
						{ if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4; }
					else
						{ if(imp) *imp = FOUT_IMPOSSIBLE_REASON_5; }
					if(result_code) *result_code = 14;
					return 0;
				}
			}
			if(result_code) *result_code = 15;
			return 1;
		}
		if(Check_DSTx_Sensor(POS_FORK_1, FORK_MOVE_RIGHT))
		{
			if(m_St.PosFork1.Position2.Bit.ForkCenter)
			{
				if(Get_DI_State(IN_DSTR1))
					{ if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4; }
				else
					{ if(imp) *imp = FOUT_IMPOSSIBLE_REASON_5; }
				if(result_code) *result_code = 14;
				return 0;
			}
		}
		if(result_code) *result_code = 15;
		return 1;
	}

	if(dir_left)
	{
		if(posno == 0)
		{
			if(Get_DI_State(IN_DSTL1))
			{
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
				if(result_code) *result_code = 22;
				return 0;
			}
			if(result_code) *result_code = 23;
			return 1;
		}
		if(posno == (INT08S)(-1))
		{
			if(m_St.PosFork1.Position2.Bit.ForkLeft1)
			{
				if(m_ExtSEnv2.ForkDrive.ForkPosDepth.mFEL == 0)
				{
					if(imp) *imp = FOUT_IMPOSSIBLE_REASON_8;
					if(result_code) *result_code = 24;
					return 0;
				}
				if(Get_DI_State(IN_DSTLR1))
				{
					if(imp) *imp = FOUT_IMPOSSIBLE_REASON_6;
					if(result_code) *result_code = 25;
					return 0;
				}
			}
			if(result_code) *result_code = 26;
			return 1;
		}
		if(posno == (INT08S)(-2))
		{
			if(m_St.PosFork1.Position2.Bit.ForkLeft3)
			{
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_8;
				if(result_code) *result_code = 28;
				return 0;
			}
			if(result_code) *result_code = 29;
			return 1;
		}
	}
	else
	{
		if(posno == 0)
		{
			if(Get_DI_State(IN_DSTR1))
			{
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_4;
				if(result_code) *result_code = 22;
				return 0;
			}
			if(result_code) *result_code = 23;
			return 1;
		}
		if(posno == (INT08S)1)
		{
			if(m_St.PosFork1.Position2.Bit.ForkRight1)
			{
				if(m_ExtSEnv2.ForkDrive.ForkPosDepth.mFER == 0)
				{
					if(imp) *imp = FOUT_IMPOSSIBLE_REASON_9;
					if(result_code) *result_code = 24;
					return 0;
				}
				if(Get_DI_State(IN_DSTRR1))
				{
					if(imp) *imp = FOUT_IMPOSSIBLE_REASON_6;
					if(result_code) *result_code = 25;
					return 0;
				}
			}
			if(result_code) *result_code = 26;
			return 1;
		}
		if(posno == (INT08S)2)
		{
			if(m_St.PosFork1.Position2.Bit.ForkRight3)
			{
				if(imp) *imp = FOUT_IMPOSSIBLE_REASON_9;
				if(result_code) *result_code = 28;
				return 0;
			}
			if(result_code) *result_code = 29;
			return 1;
		}
	}

	if(result_code) *result_code = 15;
	return 1;
}

/* ======================================================================
 * 3POS: VEXI StationSet.ForkDepth ↔ ForkPosDepth(mFHL/mFML/mFEL …) 매칭
 *  - 일치 단 = 그 스테이션의 목적 정위치 단
 *  - 스테이션 위에서는 그 단까지만 추가 진출 허용
 *  - 랙에서는 Row 1·2(좌) / 3·4(우) 더블딥 규칙 + PosNo ±3
 * ====================================================================== */
enum
{
	RS_DEPTH_SLOT_NONE = 0,
	RS_DEPTH_SLOT_HALF,		/* FHL / FHR */
	RS_DEPTH_SLOT_MID,		/* FML / FMR */
	RS_DEPTH_SLOT_FULL		/* FEL / FER */
};

/* Station ForkDepth mm 가 어느 랙 뎁스와 같은지. 일치 없으면 NONE. */
static INT08U RackSetting_MatchStationDepthSlot(INT16S st_depth)
{
	ForkPosDepthSTR *d = &m_ExtSEnv2.ForkDrive.ForkPosDepth;

	if(st_depth == 0)
		return RS_DEPTH_SLOT_NONE;

	if(st_depth < 0)
	{
		if((d->mFHL != 0) && (st_depth == d->mFHL)) return RS_DEPTH_SLOT_HALF;
		if((d->mFML != 0) && (st_depth == d->mFML)) return RS_DEPTH_SLOT_MID;
		if((d->mFEL != 0) && (st_depth == d->mFEL)) return RS_DEPTH_SLOT_FULL;
	}
	else
	{
		if((d->mFHR != 0) && (st_depth == d->mFHR)) return RS_DEPTH_SLOT_HALF;
		if((d->mFMR != 0) && (st_depth == d->mFMR)) return RS_DEPTH_SLOT_MID;
		if((d->mFER != 0) && (st_depth == d->mFER)) return RS_DEPTH_SLOT_FULL;
	}

	return RS_DEPTH_SLOT_NONE;
}

/* 슬롯 → 허용 |Fork_PosNo| 상한 (센터0, Half1, Mid2, Full3) */
static INT08U RackSetting_3PosSlotMaxAbsPosNo(INT08U slot)
{
	if(slot == RS_DEPTH_SLOT_HALF) return 1;
	if(slot == RS_DEPTH_SLOT_MID)  return 2;
	if(slot == RS_DEPTH_SLOT_FULL) return 3;
	return 0;
}

/* to_left=1: 좌로 더 나감. 현재 |깊이| < max 이면 허용. */
static INT08U RackSetting_3PosAllowFurther(INT08S pos_no, INT08U to_left, INT08U max_abs)
{
	INT08S depth;

	if(max_abs == 0)
		return 0;

	if(to_left)
	{
		if(pos_no > 0)
			return 0;
		depth = (INT08S)(-pos_no);	/* 0,1,2,3 */
	}
	else
	{
		if(pos_no < 0)
			return 0;
		depth = pos_no;
	}

	return (depth < (INT08S)max_abs) ? 1 : 0;
}

/* 3POS + 스테이션: 매칭 단 밖으로 더 못 나가게 OK 강등 */
static void RackSetting_Apply3PosStationDepthGate(ForkPosInfo *pPos, INT08U invFork,
	INT08U *imp_l, INT08U *imp_r, INT08U *res_l, INT08U *res_r)
{
	INT08U st_idx;
	INT16S st_depth;
	INT08U slot;
	INT08U max_abs;

	if(m_ExtSEnv.Machine.mType.Fork_Type != FORK_TYPE_DOUBLE_DEEP_3POS)
		return;
	if((pPos == 0) || (pPos->St_No == 0))
		return;
	if(pPos->St_No > m_ExtSEnv1.StationEnv.TotalUseCnt)
		return;

	st_idx = (INT08U)(pPos->St_No - 1);
	st_depth = m_ExtSEnv1.StationEnv.StationSet[st_idx].ForkDepth;
	slot = RackSetting_MatchStationDepthSlot(st_depth);
	if(slot == RS_DEPTH_SLOT_NONE)
		return;

	max_abs = RackSetting_3PosSlotMaxAbsPosNo(slot);

	/* 스테이션 방향(부호) 쪽으로만 제한. 반대측은 기존 OK 유지. */
	if(st_depth < 0)
	{
		if(m_St.Inv_St[invFork].Status1.ForkOut_Left_OK)
		{
			if(RackSetting_3PosAllowFurther(pPos->Fork_PosNo, 1, max_abs) == 0)
			{
				m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
				if(imp_l) *imp_l = FOUT_IMPOSSIBLE_REASON_8;
				if(res_l) *res_l = 60;	/* 3POS station depth limit L */
			}
		}
	}
	else if(st_depth > 0)
	{
		if(m_St.Inv_St[invFork].Status1.ForkOut_Right_OK)
		{
			if(RackSetting_3PosAllowFurther(pPos->Fork_PosNo, 0, max_abs) == 0)
			{
				m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
				if(imp_r) *imp_r = FOUT_IMPOSSIBLE_REASON_9;
				if(res_r) *res_r = 61;	/* 3POS station depth limit R */
			}
		}
	}
}

// //261209_PCE 추가 — 포크 진출 인가 통합
// Check_Fork_Out_Enable_State() 와 동일 역할/흐름 (본문 이식). s_fpForkEnable 배정용.
// nFork: POS_FORK_1 / POS_FORK_2 — 동일 로직, Pos/Inv/DST DI 손잡이만 분기.
static void RackSetting_CheckForkOutEnableOne(INT08U nFork)
{
	INT08U nResult = 0;
	INT08U nCheckFlag = 0;
	INT08U i = 0, j = 0;

	INT08U nLiftUpFlag = 0;
	INT08U nLiftDownFlag = 0;

	static INT08U s_Result_Code_Left = 0;
	static INT08U s_Result_Code_Right = 0;

	static INT08U s_Impossible_Code_Left = 0;
	static INT08U s_Impossible_Code_Right = 0;

	INT32U nTravInPos_Upper = 0;
	INT32U nTravInPos_Lower = 0;
	INT32U nLiftInPos_Upper = 0;
	INT32U nLiftInPos_Lower = 0;

	INT32U nLiftInPos_Upper1[2] = { 0, };
	INT32U nLiftInPos_Lower1[2] = { 0, };

	INT08U nCheck_ForkOut_Enable = 0;
	CellPosSTR nTmpRackPostion;

	ForkPosInfo *pPos;
	INT08U invFork;
	INT08U nForkId = nFork;
	INT08U di_dstl, di_dstr, di_dstle, di_dstre;
	INT08U di_dstlr, di_dstrr, di_odstl, di_odstr;
	INT08U write_fout_reason;
	static INT08U s_Force_ForkOut_Enable;
	INT32U nProcTime = 0;

	nProcTime = m_pgmEnv.timer100us;

	if (nForkId == POS_FORK_2)
	{
		pPos = &m_St.PosFork2;
		invFork = INV_FORK_2;
		di_dstl = IN_DSTL2;
		di_dstr = IN_DSTR2;
		di_dstle = IN_DSTLe2;
		di_dstre = IN_DSTRe2;
		di_dstlr = IN_DSTLR2;
		di_dstrr = IN_DSTRR2;
		di_odstl = IN_ODSTL2;
		di_odstr = IN_ODSTR2;
		write_fout_reason = 0;

		/* 동일 캐리지: Trav/Lift 정위치·셀주소는 Fork1과 공유. Position2/PosNo는 Status(Fork2) 담당. */
		pPos->St_No = m_St.PosFork1.St_No;
		pPos->Bay_No = m_St.PosFork1.Bay_No;
		pPos->Level_No = m_St.PosFork1.Level_No;
		pPos->Position1 = m_St.PosFork1.Position1;
	}
	else
	{
		pPos = &m_St.PosFork1;
		invFork = INV_FORK_1;
		di_dstl = IN_DSTL1;
		di_dstr = IN_DSTR1;
		di_dstle = IN_DSTLe1;
		di_dstre = IN_DSTRe1;
		di_dstlr = IN_DSTLR1;
		di_dstrr = IN_DSTRR1;
		di_odstl = IN_ODSTL1;
		di_odstr = IN_ODSTR1;
		write_fout_reason = 1;
	}

	if (m_St.SRM_Mode.Bit.Setup || m_St.SRM_Mode.Bit.Force)
	{
		// 셋업모드  항시 포크 진출가능
		s_Result_Code_Left = 50;
		s_Result_Code_Right = 50;

		s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
		s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;

		m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
		m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
	}
	else if (m_St.SRM_Mode.Bit.Auto || m_St.SRM_Mode.Bit.Manual)
	{
		if (pPos->St_No > 0) //현재의 크레인이 스테이션 위로 번호가 있는경우, 즉 스테이션인 경우(내가 새로만든 함수는 이 플래그가 0일때를 안봐도 된다, 중복을 건너뛰므로
		{
			nCheckFlag = 0;
			for (i = 0; i < m_ExtSEnv1.StationEnv.TotalUseCnt; i++)
			{
				nTravInPos_Upper = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.TravPos \
					+ m_ExtSEnv2.TravDrive.InPos_Tolerance + m_ExtSEnv2.TravDrive.InPos_Hysteresis;
				nTravInPos_Lower = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.TravPos \
					- m_ExtSEnv2.TravDrive.InPos_Tolerance - m_ExtSEnv2.TravDrive.InPos_Hysteresis;
                 //StationSet에 Inposition 값 중 .TravPos는 VEXI 스테이션 설정에 저장한 값일 뿐이다.
				nLiftInPos_Upper = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.LiftPos \
					+ m_ExtSEnv2.LiftDrive.InPos_Tolerance + m_ExtSEnv2.LiftDrive.InPos_Hysteresis;
				nLiftInPos_Lower = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.LiftPos \
					- m_ExtSEnv2.LiftDrive.InPos_Tolerance - m_ExtSEnv2.LiftDrive.InPos_Hysteresis;
                //승강 정위치 상한선(상위치 아님) 기준에는 VEXI설정 승강위치 + 승강드라이브의 톨러렌스와 히스테리 시스값을 더한 값이 상승 정위치로 들어간다.
				nLiftInPos_Upper1[0] = nLiftInPos_Upper + m_ExtSEnv1.StationEnv.StationSet[i].LevelUpOffset; //상위치의 상한위치 + 상승 정위치 offset 값 적용
				nLiftInPos_Lower1[0] = nLiftInPos_Lower + m_ExtSEnv1.StationEnv.StationSet[i].LevelUpOffset; //상위치의 하한위치 + 상승 정위치 offset 값 적용

				nLiftInPos_Upper1[1] = nLiftInPos_Upper + m_ExtSEnv1.StationEnv.StationSet[i].LevelDnOffset; //하위치의 상한위치 + 하강 정위치 offset 값 적용
				nLiftInPos_Lower1[1] = nLiftInPos_Lower + m_ExtSEnv1.StationEnv.StationSet[i].LevelDnOffset; //하위치의 하한위치 + 하강 정위치 offset 값 적용

				// 정위치 플랙그 확인안하고 위치값으로 정위치 확인하는 이유? 스테이션 정위치는 수동조작 이벤트 시 갱신됨.
				// 같은 주행위치에 스테이션이 좌우에 있는 경우.
				if (m_ExtSEnv1.StationEnv.StationSet[i].ForkDepth < 0) //좌측으로 뻗을때
				{
					if ((m_St.Inv_St[INV_TRAVEL].Current_Pos <= nTravInPos_Upper) \
						&& (m_St.Inv_St[INV_TRAVEL].Current_Pos >= nTravInPos_Lower)) //인버터 주행 현재 위치 <= 주행위치 상한선 && 인버터 현재위치 >= 주행위치 하한선
					{
						if ((m_St.Inv_St[INV_HOIST].Current_Pos <= nLiftInPos_Upper1[0]) \
							&& (m_St.Inv_St[INV_HOIST].Current_Pos >= nLiftInPos_Lower1[0])) //인버터 승강 현재 위치 <= 승강 상한위치 + offset값 적용 && 인버터 승강 현재 위치 >= 승강 하한위치 + offset값 적용
						{
							// 승강 상위치 풀래그룰 1로 변경
							nCheckFlag = 1;

							if (pPos->Position2.Bit.ForkLeft3) //포크가 이미 좌측끝에 있으면 더못뻗게 알람
							{
								s_Result_Code_Left = 1;
								s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
								m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
							}
							else //포크가 좌측끝이 아니라면
							{
								if ((Check_St_ForkOut_DSTx_1(i)) == 0) //스테이션에서 이중입고 검사 통과(검사 하지 않음)
								{
									s_Result_Code_Left = 2; //미들 위치로 뻗는다
									s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE; //진출금지 해제
									m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
								}
								else //스테이션에서 이중입고 검사를 실시할떄
								{
									// 이중입고감지
									if (pPos->Position2.Bit.ForkCenter) //포크가 센터인 경우
									{
										if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP) //싱글딥 타입인 경우
										{
											if (Get_DI_State(di_dstl)) //DSTL이 감지되는 경우
											{
												s_Result_Code_Left = 3;
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_4;
											}
											else
											{
												if (Get_DI_State(di_dstle))
												{
													s_Result_Code_Left = 4;
													s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_5;
												}
												else
												{
													s_Result_Code_Left = 5;
													s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_4;
												}
											}
										}
										else
										{
											/* 2POS/3POS 스테이션 센터: DSTL — 이후 3POS 게이트가 매칭 단까지 제한 */
											if (Get_DI_State(di_dstl))
											{
												s_Result_Code_Left = 6;
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_4;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
											}
											else
											{
												s_Result_Code_Left = 23;
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
											}
										}

										if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP)
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
									}
									else //포크가 센터가 아닌경우 뻗을 수 있음
									{
										s_Result_Code_Left = 2;
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
									}
								}
							}
						} //승강이 상위치의 상하한 위치 offset 검사를 통과하고 하위치의 상하한 offset 검사를 하는 경우에 대한 case 문임
						else if ((m_St.Inv_St[INV_HOIST].Current_Pos <= nLiftInPos_Upper1[1]) \
							&& (m_St.Inv_St[INV_HOIST].Current_Pos >= nLiftInPos_Lower1[1]))
						{
							// 승강 하위치
							nCheckFlag = 2;

							if (pPos->Position2.Bit.ForkLeft3) //포그가 왼쪽으로 다 뻗어있는 경우
							{
								s_Result_Code_Left = 7;
								s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
								m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
							}
							else //포크가 왼쪽으로 다뻗은 경우가 아닌경우
							{
								// 승강하위치 - 정위치확인
								if (m_St.Inv_St[invFork].Status1.GoodsFlag_Or_MoveHome) //주행승강 홈복귀할때 error 띄움
								{
									s_Result_Code_Left = 8;
									s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_3;
									m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
								}
								else //주행 승강이 홈복귀가 아닌경우에 뻗을 수 있게 하고, 포크 진출 허용
								{
									s_Result_Code_Left = 9;
									s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
									m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
								}
							}
						}
						else // 승강이 하위치의 상하한 offset 범위에 없는 경우
						{
							s_Result_Code_Left = 10;
							s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_2;
							m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
						}
					}//주행이 인포지션에 있지 않은 경우
					else
					{
						s_Result_Code_Left = 11;
						s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_1;
						m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
					}

				}

				if (nCheckFlag != 0)
				{
					// 승강 정위치 확인 및 포크 진출 처리 완료.
					// 인터락 확인 추가 여부??
					break;
				}
			}

			nCheckFlag = 0;
			for (i = 0; i < m_ExtSEnv1.StationEnv.TotalUseCnt; i++)
			{
				nTravInPos_Upper = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.TravPos \
					+ m_ExtSEnv2.TravDrive.InPos_Tolerance + m_ExtSEnv2.TravDrive.InPos_Hysteresis;
				nTravInPos_Lower = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.TravPos \
					- m_ExtSEnv2.TravDrive.InPos_Tolerance - m_ExtSEnv2.TravDrive.InPos_Hysteresis;

				nLiftInPos_Upper = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.LiftPos \
					+ m_ExtSEnv2.LiftDrive.InPos_Tolerance + m_ExtSEnv2.LiftDrive.InPos_Hysteresis;
				nLiftInPos_Lower = m_ExtSEnv1.StationEnv.StationSet[i].InPosition.LiftPos \
					- m_ExtSEnv2.LiftDrive.InPos_Tolerance - m_ExtSEnv2.LiftDrive.InPos_Hysteresis;

				nLiftInPos_Upper1[0] = nLiftInPos_Upper + m_ExtSEnv1.StationEnv.StationSet[i].LevelUpOffset;
				nLiftInPos_Lower1[0] = nLiftInPos_Lower + m_ExtSEnv1.StationEnv.StationSet[i].LevelUpOffset;

				nLiftInPos_Upper1[1] = nLiftInPos_Upper + m_ExtSEnv1.StationEnv.StationSet[i].LevelDnOffset;
				nLiftInPos_Lower1[1] = nLiftInPos_Lower + m_ExtSEnv1.StationEnv.StationSet[i].LevelDnOffset;

				if (m_ExtSEnv1.StationEnv.StationSet[i].ForkDepth > 0)
				{
					if ((m_St.Inv_St[INV_TRAVEL].Current_Pos <= nTravInPos_Upper) \
						&& (m_St.Inv_St[INV_TRAVEL].Current_Pos >= nTravInPos_Lower))
					{
						if ((m_St.Inv_St[INV_HOIST].Current_Pos <= nLiftInPos_Upper1[0]) \
							&& (m_St.Inv_St[INV_HOIST].Current_Pos >= nLiftInPos_Lower1[0]))
						{
							// 승강 상위치
							nCheckFlag = 1;

							if (pPos->Position2.Bit.ForkRight3)
							{
								// 우 끝위치인 경우, 포크 우측 진출 불가
								s_Result_Code_Right = 1;
								s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_8;
								m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
							}
							else
							{
								if ((Check_St_ForkOut_DSTx_1(i)) == 0)
								{
									s_Result_Code_Right = 2;
									s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
									m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
								}
								else
								{
									// 이중입고감지
									if (pPos->Position2.Bit.ForkCenter)
									{
										if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP)
										{
											if (Get_DI_State(di_dstr))
											{
												s_Result_Code_Right = 3;
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_4;
											}
											else
											{
												if (Get_DI_State(di_dstre))
												{
													s_Result_Code_Right = 4;
													s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_5;
												}
												else
												{
													s_Result_Code_Right = 5;
													s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_4;
												}
											}
										}
										else
										{
											/* 2POS/3POS 스테이션 센터: DSTR — 이후 3POS 게이트가 매칭 단까지 제한 */
											if (Get_DI_State(di_dstr))
											{
												s_Result_Code_Right = 6;
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_4;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
											}
											else
											{
												s_Result_Code_Right = 23;
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
											}
										}

										if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP)
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
									}
									else
									{
										s_Result_Code_Right = 2;
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
									}
								}
							}
						}
						else if ((m_St.Inv_St[INV_HOIST].Current_Pos <= nLiftInPos_Upper1[1]) \
							&& (m_St.Inv_St[INV_HOIST].Current_Pos >= nLiftInPos_Lower1[1]))
						{
							// 승강 하위치
							nCheckFlag = 2;

							if (pPos->Position2.Bit.ForkRight3)
							{
								// 우 끝위치인 경우, 포크 우측 진출 불가
								s_Result_Code_Right = 7;
								s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_8;
								m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
							}
							else
							{
								// 승강하위치 - 정위치확인
								if (m_St.Inv_St[invFork].Status1.GoodsFlag_Or_MoveHome)
								{
									s_Result_Code_Right = 8;
									s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_3;
									m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
								}
								else
								{
									s_Result_Code_Right = 9;
									s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
									m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
								}
							}
						}
						else
						{
							s_Result_Code_Right = 10;
							s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_2;
							m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
						}
					}
					else
					{
						s_Result_Code_Right = 11;
						s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_1;
						m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
					}
				}

				if (nCheckFlag != 0)
				{
					// 승강 정위치 확인 및 포크 진출 처리 완료.
					// 인터락 확인 추가 여부??
					break;
				}
			}
		}
		else // pPos->St_No == 0 스테이션 넘버가 0이면 랙으로 인식한다.
		{
			// Rack 
			if (1/*m_St.Inv_St[INV_TRAV].Status1.InPosition \
				&& m_St.Inv_St[INV_LIFT].Status1.InPosition*/)
			{
				if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_SINGLE_DEEP)
				{
					if (pPos->Position1.Bit.Trav_Left)
					{
						if (pPos->Position1.Bit.LiftUp_Left \
							|| pPos->Position1.Bit.LiftDown_Left)
						{
							if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFEL == 0)
							{
								// 포크 좌측 정위치 설정값이 0이면, 진출 불가 처리
								s_Result_Code_Left = 12;
								s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
								m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
							}
							else
							{
								// 포크 위치에 따라 처리해야 함.
								if (pPos->Position2.Bit.ForkLeft3)
								{
									// 포크 좌측 정위치이면, 포크 우측 진출 불가
									s_Result_Code_Left = 13;
									s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
									m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
								}
								else
								{
									if (pPos->Position1.Bit.LiftUp_Left)
									{
										if (Check_DSTx_Sensor(nForkId, FORK_MOVE_LEFT))
										{
											if (pPos->Position2.Bit.ForkCenter)
											{
												if (Get_DI_State(di_dstl))
												{
													s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_4;
												}
												else
												{
													s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_5;
												}
												s_Result_Code_Left = 14;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
											}
											else
											{
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
												s_Result_Code_Left = 15;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
											}
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 15;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}
									else if (pPos->Position1.Bit.LiftDown_Left)
									{
										if (m_St.Inv_St[invFork].Status1.GoodsFlag_Or_MoveHome)
										{
											// 승강 하위치에서 캐리지에 화물이 실려있는 경우, 포크 진출 금지
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_3;
											s_Result_Code_Left = 16;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 17;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}

									if (m_St.Inv_St[invFork].Status1.ForkOut_Left_OK)
									{
										memset((INT08U*)&nTmpRackPostion, 0, sizeof(CellPosSTR));

										nTmpRackPostion.Row_ID = 1;
										nTmpRackPostion.Bay_ID = pPos->Bay_No;
										nTmpRackPostion.Level_ID = pPos->Level_No;

										if (Check_Prohibit_Rack(&nTmpRackPostion))
										{
											s_Result_Code_Left = 20;
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_11;

											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
									}
								}
							}
						}
						else
						{
							s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_2;
							s_Result_Code_Left = 18;
							m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
						}
					}
					else
					{
						s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_1;
						s_Result_Code_Left = 19;
						m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
					}

					if (pPos->Position1.Bit.Trav_Right)
					{
						// 포크 위치에 따라 처리해야 함.
						if (pPos->Position1.Bit.LiftUp_Right \
							|| pPos->Position1.Bit.LiftDown_Right)
						{
							if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFER == 0)
							{
								// 포크 좌측 정위치 설정값이 0이면, 진출 불가 처리
								s_Result_Code_Right = 12;
								s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
								m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
							}
							else
							{
								if (pPos->Position2.Bit.ForkRight3)
								{
									// 포크 우측 정위치이면, 포크 우측 진출 불가
									s_Result_Code_Right = 13;
									s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
									m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
								}
								else
								{
									if (pPos->Position1.Bit.LiftUp_Right)
									{
										if (Check_DSTx_Sensor(nForkId, FORK_MOVE_RIGHT))
										{
											if (pPos->Position2.Bit.ForkCenter)
											{
												if (Get_DI_State(di_dstr))
												{
													s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_4;
												}
												else
												{
													s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_5;
												}
												s_Result_Code_Right = 14;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
											}
											else
											{
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
												s_Result_Code_Right = 15;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
											}
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 15;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}

									}
									else if (pPos->Position1.Bit.LiftDown_Right)
									{
										if (m_St.Inv_St[invFork].Status1.GoodsFlag_Or_MoveHome)
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_3;
											s_Result_Code_Right = 16;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 17;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}
									}

									if (m_St.Inv_St[invFork].Status1.ForkOut_Right_OK)
									{
										memset((INT08U*)&nTmpRackPostion, 0, sizeof(CellPosSTR));

										nTmpRackPostion.Row_ID = 2;
										nTmpRackPostion.Bay_ID = pPos->Bay_No;
										nTmpRackPostion.Level_ID = pPos->Level_No;

										if (Check_Prohibit_Rack(&nTmpRackPostion))
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_11;
											s_Result_Code_Right = 20;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
									}
								}
							}
						}
						else
						{
							s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_2;
							s_Result_Code_Right = 18;
							m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
						}
					}
					else
					{
						s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_1;
						s_Result_Code_Right = 19;
						m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
					}
				}
				else if ((m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_2POS) \
					|| (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS))
				{
					if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFHL == 0)
					{
						// 좌측 싱글딥 포크 정위치값은 0이 될 수 없음.
						// 미설정 상태. 진출불가 처리.
						s_Result_Code_Left = 21;
						s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
						m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
					}
					else
					{
						if (pPos->Position1.Bit.Trav_Left)
						{
							if (pPos->Position1.Bit.LiftUp_Left)
							{
								// 포크 위치에 따라 처리해야 함.
								// 승강 상위치에서 이중입고 확인
								if (pPos->Fork_PosNo == 0)
								{
									// 포크 중심
									if (Get_DI_State(di_dstl))
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_4;
										s_Result_Code_Left = 22;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
									}
									else
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Left = 23;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == (-1))
								{
									/* 좌1 Half: 2POS→Full(mFEL), 3POS→Mid(mFML) */
									if (pPos->Position2.Bit.ForkLeft1)
									{
										INT16S next_depth = (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS) \
											? m_ExtSEnv2.ForkDrive.ForkPosDepth.mFML \
											: m_ExtSEnv2.ForkDrive.ForkPosDepth.mFEL;

										if (next_depth == 0)
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
											s_Result_Code_Left = 24;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
										else if (Get_DI_State(di_dstlr))
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_6;
											s_Result_Code_Left = 25;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 26;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}
									else
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Left = 27;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == (-2))
								{
									if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS)
									{
										/* 3POS 좌 Mid(FML): 더 나가면 Full. Mid 정위치면 FEL/DSTLR 확인 */
										if (pPos->Position2.Bit.ForkLeft2)
										{
											if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFEL == 0)
											{
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
												s_Result_Code_Left = 28;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
											}
											else if (Get_DI_State(di_dstlr))
											{
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_6;
												s_Result_Code_Left = 25;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
											}
											else
											{
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
												s_Result_Code_Left = 29;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
											}
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 29;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}
									else
									{
										/* 2POS 좌2 = Full 끝단 */
										if (pPos->Position2.Bit.ForkLeft3)
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
											s_Result_Code_Left = 28;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 29;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}
								}
								else if ((pPos->Fork_PosNo == (-3)) \
									&& (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS))
								{
									/* 3POS 좌 Full(FEL) 끝 */
									if (pPos->Position2.Bit.ForkLeft3)
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
										s_Result_Code_Left = 28;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
									}
									else
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Left = 29;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
									}
								}
							}
							else if (pPos->Position1.Bit.LiftDown_Left)
							{
								if (pPos->Fork_PosNo == 0)
								{
									// 포크 중심
									if (m_St.Inv_St[invFork].Status1.GoodsFlag_Or_MoveHome)
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_3;
										s_Result_Code_Left = 30;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
									}
									else
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Left = 31;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == (-1))
								{
									if (pPos->Position2.Bit.ForkLeft1)
									{
										INT16S next_depth = (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS) \
											? m_ExtSEnv2.ForkDrive.ForkPosDepth.mFML \
											: m_ExtSEnv2.ForkDrive.ForkPosDepth.mFEL;

										if (next_depth == 0)
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
											s_Result_Code_Left = 32;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
										else if (Get_DI_State(di_odstl))
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_7;
											s_Result_Code_Left = 33;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 34;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}
									else
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Left = 35;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == (-2))
								{
									if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS)
									{
										/* 3POS 하위치 Mid: Full로 더 나갈 때 ODST */
										if (pPos->Position2.Bit.ForkLeft2)
										{
											if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFEL == 0)
											{
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
												s_Result_Code_Left = 36;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
											}
											else if (Get_DI_State(di_odstl))
											{
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_7;
												s_Result_Code_Left = 33;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
											}
											else
											{
												s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
												s_Result_Code_Left = 37;
												m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
											}
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 37;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}
									else
									{
										if (pPos->Position2.Bit.ForkLeft3)
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
											s_Result_Code_Left = 36;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
										}
										else
										{
											s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Left = 37;
											m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
										}
									}
								}
								else if ((pPos->Fork_PosNo == (-3)) \
									&& (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS))
								{
									if (pPos->Position2.Bit.ForkLeft3)
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_8;
										s_Result_Code_Left = 36;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
									}
									else
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Left = 37;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 1;
									}
								}
							}
							else
							{
								s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_2;
								s_Result_Code_Left = 38;
								m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
							}

							if (m_St.Inv_St[invFork].Status1.ForkOut_Left_OK)
							{
								memset((INT08U*)&nTmpRackPostion, 0, sizeof(CellPosSTR));

								nTmpRackPostion.Bay_ID = pPos->Bay_No;
								nTmpRackPostion.Level_ID = pPos->Level_No;

								/* 금지랙: 좌 Center→Row2, Half/Mid/Full→Row1 */
								if (pPos->Position2.Bit.ForkCenter)
								{
									nTmpRackPostion.Row_ID = 2;
									if (Check_Prohibit_Rack(&nTmpRackPostion))
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_11;
										s_Result_Code_Left = 40;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
									}
								}
								else if (pPos->Position2.Bit.ForkLeft1 \
									|| pPos->Position2.Bit.ForkLeft2 \
									|| pPos->Position2.Bit.ForkLeft3)
								{
									nTmpRackPostion.Row_ID = 1;
									if (Check_Prohibit_Rack(&nTmpRackPostion))
									{
										s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_11;
										s_Result_Code_Left = 41;
										m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
									}
								}
							}
						}
						else
						{
							s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_1;
							s_Result_Code_Left = 39;
							m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
						}
					}

					if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFHR == 0)
					{
						// 좌측 싱글딥 포크 정위치값은 0이 될 수 없음.
						// 미설정 상태. 진출불가 처리.
						s_Result_Code_Right = 21;
						s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
						m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
					}
					else
					{
						if (pPos->Position1.Bit.Trav_Right)
						{
							if (pPos->Position1.Bit.LiftUp_Right)
							{
								// 승강 상위치에서는 이중입고 센서 확인
								// 포크 위치에 따라 처리해야 함.
								if (pPos->Fork_PosNo == 0)
								{
									// 중심
									if (Get_DI_State(di_dstr))
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_4;
										s_Result_Code_Right = 22;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
									}
									else
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Right = 23;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == 1)
								{
									/* 우1 Half: 2POS→Full(mFER), 3POS→Mid(mFMR) */
									if (pPos->Position2.Bit.ForkRight1)
									{
										INT16S next_depth = (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS) \
											? m_ExtSEnv2.ForkDrive.ForkPosDepth.mFMR \
											: m_ExtSEnv2.ForkDrive.ForkPosDepth.mFER;

										if (next_depth == 0)
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
											s_Result_Code_Right = 24;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
										else if (Get_DI_State(di_dstrr))
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_6;
											s_Result_Code_Right = 25;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 26;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}
									}
									else
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Right = 27;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == 2)
								{
									if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS)
									{
										/* 3POS 우 Mid(FMR) → Full */
										if (pPos->Position2.Bit.ForkRight2)
										{
											if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFER == 0)
											{
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
												s_Result_Code_Right = 28;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
											}
											else if (Get_DI_State(di_dstrr))
											{
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_6;
												s_Result_Code_Right = 25;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
											}
											else
											{
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
												s_Result_Code_Right = 29;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
											}
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 29;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}
									}
									else
									{
										/* 2POS 우2 = Full 끝단 */
										if (pPos->Position2.Bit.ForkRight3)
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
											s_Result_Code_Right = 28;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 29;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}
									}
								}
								else if ((pPos->Fork_PosNo == 3) \
									&& (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS))
								{
									if (pPos->Position2.Bit.ForkRight3)
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
										s_Result_Code_Right = 28;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
									}
									else
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Right = 29;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
									}
								}
							}
							else if (pPos->Position1.Bit.LiftDown_Right)
							{
								if (pPos->Fork_PosNo == 0)
								{
									// 중심
									if (m_St.Inv_St[invFork].Status1.GoodsFlag_Or_MoveHome)
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_3;
										s_Result_Code_Right = 30;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
									}
									else
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Right = 31;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == 1)
								{
									if (pPos->Position2.Bit.ForkRight1)
									{
										INT16S next_depth = (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS) \
											? m_ExtSEnv2.ForkDrive.ForkPosDepth.mFMR \
											: m_ExtSEnv2.ForkDrive.ForkPosDepth.mFER;

										if (next_depth == 0)
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
											s_Result_Code_Right = 32;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
										else if (Get_DI_State(di_odstr))
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_7;
											s_Result_Code_Right = 33;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 34;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}
									}
									else
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Right = 35;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
									}
								}
								else if (pPos->Fork_PosNo == 2)
								{
									if (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS)
									{
										if (pPos->Position2.Bit.ForkRight2)
										{
											if (m_ExtSEnv2.ForkDrive.ForkPosDepth.mFER == 0)
											{
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
												s_Result_Code_Right = 36;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
											}
											else if (Get_DI_State(di_odstr))
											{
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_7;
												s_Result_Code_Right = 33;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
											}
											else
											{
												s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
												s_Result_Code_Right = 37;
												m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
											}
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 37;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}
									}
									else
									{
										if (pPos->Position2.Bit.ForkRight3)
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
											s_Result_Code_Right = 36;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
										}
										else
										{
											s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
											s_Result_Code_Right = 37;
											m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
										}
									}
								}
								else if ((pPos->Fork_PosNo == 3) \
									&& (m_ExtSEnv.Machine.mType.Fork_Type == FORK_TYPE_DOUBLE_DEEP_3POS))
								{
									if (pPos->Position2.Bit.ForkRight3)
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_9;
										s_Result_Code_Right = 36;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
									}
									else
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_NONE;
										s_Result_Code_Right = 37;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 1;
									}
								}
							}
							else
							{
								s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_2;
								s_Result_Code_Right = 38;
								m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
							}

							if (m_St.Inv_St[invFork].Status1.ForkOut_Right_OK)
							{
								memset((INT08U*)&nTmpRackPostion, 0, sizeof(CellPosSTR));

								nTmpRackPostion.Bay_ID = pPos->Bay_No;
								nTmpRackPostion.Level_ID = pPos->Level_No;

								/* 금지랙: 우 Center→Row3, Half/Mid/Full→Row4 */
								if (pPos->Position2.Bit.ForkCenter)
								{
									nTmpRackPostion.Row_ID = 3;
									if (Check_Prohibit_Rack(&nTmpRackPostion))
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_11;
										s_Result_Code_Right = 40;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
									}
								}
								else if (pPos->Position2.Bit.ForkRight1 \
									|| pPos->Position2.Bit.ForkRight2 \
									|| pPos->Position2.Bit.ForkRight3)
								{
									nTmpRackPostion.Row_ID = 4;
									if (Check_Prohibit_Rack(&nTmpRackPostion))
									{
										s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_11;
										s_Result_Code_Right = 41;
										m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
									}
								}
							}
						}
						else
						{
							s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_1;
							s_Result_Code_Right = 39;
							m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;
						}
					}
				}
			}
			else
			{
				m_St.Inv_St[invFork].Status1.ForkOut_Left_OK = 0;
				m_St.Inv_St[invFork].Status1.ForkOut_Right_OK = 0;

				s_Result_Code_Left = 100;
				s_Result_Code_Right = 100;

				s_Impossible_Code_Left = FOUT_IMPOSSIBLE_REASON_1;
				s_Impossible_Code_Right = FOUT_IMPOSSIBLE_REASON_1;
			}
		}
	}

	/* 3POS: 스테이션 ForkDepth↔FHL/FML/FEL 매칭 단 초과 진출 금지 (Setup/Force 제외) */
	if ((m_St.SRM_Mode.Bit.Setup == 0) && (m_St.SRM_Mode.Bit.Force == 0))
	{
		RackSetting_Apply3PosStationDepthGate(pPos, invFork,
			&s_Impossible_Code_Left, &s_Impossible_Code_Right,
			&s_Result_Code_Left, &s_Result_Code_Right);
	}

	if (write_fout_reason)
	{
		m_pgmEnv.FOUT_Impossible_Reason_L = s_Impossible_Code_Left;
		m_pgmEnv.FOUT_Impossible_Reason_R = s_Impossible_Code_Right;
	}

	/*
	Set_TestStatus(DEBUG_STR_48, s_Force_ForkOut_Enable);
	Set_TestStatus(DEBUG_STR_49, m_St.Inv_St[invFork].Status1.ForkOut_Left_OK);
	Set_TestStatus(DEBUG_STR_50, s_Result_Code_Left);
	Set_TestStatus(DEBUG_STR_51, s_Impossible_Code_Left);
	Set_TestStatus(DEBUG_STR_52, m_St.Inv_St[invFork].Status1.ForkOut_Right_OK);
	Set_TestStatus(DEBUG_STR_53, s_Result_Code_Right);
	Set_TestStatus(DEBUG_STR_54, s_Impossible_Code_Right);
	*/
}

void RackSetting_CheckForkOutEnable(void)
{
	RackSetting_CheckForkOutEnableOne(POS_FORK_1);
	if (m_ExtSEnv.Machine.mType.Fork_Count == 2)
	{
		RackSetting_CheckForkOutEnableOne(POS_FORK_2);
	}
}


