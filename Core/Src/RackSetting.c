/*
 * RackSetting.c
 *
 *  Created on: Dec 2, 2026
 *      Author: hmx2180085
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
} RS_Node_t;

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
	RS_Node_t Alignment_Bay[2][MAX_BAY_NODE];		// [LEFT/RIGHT] 베이+스테이션 X 정렬본 (중복 제거 안 함)
	RS_Node_t Alignment_Level[2][MAX_LEVEL_NODE];	// [LEFT/RIGHT] 레벨+스테이션 Y 정렬본 (중복 제거 안 함)
	INT16U BayNode_Count[2];				// [LEFT/RIGHT] Alignment_Bay 에 들어있는 유효 노드 수
	INT16U LevelNode_Count[2];				// [LEFT/RIGHT] Alignment_Level 에 들어있는 유효 노드 수

	INT08U Ready;							// 1 = 정렬본 생성 완료, 0 = 미완료 또는 재생성 중
} RackSetting_t;

static RackSetting_t Rack;		// 이 모듈의 전체 데이터 (외부 비공개, 접근은 RackSetting_* 함수로만)


///---------------------------------------------
/// 구조체 복사 데이터 재가공
///---------------------------------------------

//같은 Position일 경우 기존항목뒤로 밀어넣음
static INT08U Insert_Function(RS_Node_t* a, INT16U* cnt, INT16U max, RS_Node_t n)
{
	INT16U i;

	if(*cnt >= max)
		return ERR_OVERFLOW;

	i = *cnt;
	while((i>0 && (a[i-1].POSITION > n.POSITION)))
	{
		a[i] = a[i-1];
		i--;
	}

	a[i] = n;
	(*cnt)++;
	return OK;
}

static INT08U RackSetting_Load(void)
{
	INT16U i;

	Rack.Ready = 0;

	//사전 config 검사
	if(!Check_RackEnv_Config())
	{
		return ERR_CONFIG;
	}
	if(!Check_CellEnv_Config())
	{
		return ERR_CONFIG;
	}
	if(!Check_StationEnv_Config())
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

	Rack.Bay_Start = m_ExtSEnv2.TravDrive.ManualDrive.StartPos;
	Rack.Bay_End = m_ExtSEnv2.TravDrive.ManualDrive.EndPos;
	Rack.Level_Start = m_ExtSEnv2.LiftDrive.ManualDrive.StartPos;
	Rack.Level_End = m_ExtSEnv2.LiftDrive.ManualDrive.EndPos;

	return OK;
}

static INT08U RackSetting_Build(void)
{
	INT16U i;
	INT08U s, r;
	RS_Node_t n;

	Rack.Ready = 0;
	memset(Rack.BayNode_Count, 0, sizeof(Rack.BayNode_Count));
	memset(Rack.LevelNode_Count, 0, sizeof(Rack.LevelNode_Count));

	for(s=LEFT; s<=RIGHT; s++)
	{
		for(i=0; i<Rack.Bay_Count; i++)
		{
			n.POSITION = Rack.Bay_Position[s][i];
			n.ID = i+1;
			n.KIND = KIND_BAY;
			n.SIDE = s;
			r = Insert_Function(Rack.Alignment_Bay[s], &Rack.BayNode_Count[s], MAX_BAY_NODE, n);
			if(r)
				return r;
		}
		for(i=0; i<Rack.Level_Count; i++)
		{
			n.POSITION = Rack.Level_Position[s][i];
			n.ID = i+1;
			n.KIND = KIND_LEVEL;
			n.SIDE = s;
			r = Insert_Function(Rack.Alignment_Level[s], &Rack.LevelNode_Count[s], MAX_LEVEL_NODE, n);
			if(r)
				return r;
		}
	}

	for(i=0; i<Rack.Station_Count; i++)
	{
		s=(Rack.st[i].ForkDepth<0) ? LEFT: RIGHT;
		n.ID = i+1;
		n.KIND = KIND_STATION;
		n.SIDE = s;

		n.POSITION = Rack.st[i].InPosition.TravPos;
		r = Insert_Function(Rack.Alignment_Bay[s], &Rack.BayNode_Count[s], MAX_BAY_NODE, n);
		if(r)
			return r;

		n.POSITION = Rack.st[i].InPosition.LiftPos;
		r = Insert_Function(Rack.Alignment_Level[s], &Rack.LevelNode_Count[s], MAX_LEVEL_NODE, n);
		if(r)
			return r;
	}
	Rack.Ready = 1;
	return OK;
}

//외부 호출 가능 함수

INT08U RackSetting_Init(void) //부팅 0x95, 0x99 수신후 호출
{
	INT08U r = RackSetting_Load();
	if(r)
		return r;
	return RackSetting_Build();
}

INT08U RackSetting_Isready(void)
{
	return Rack.Ready;
}

INT16U RackSetting_GetBayNodeCount(INT08U side)
{
	return Rack.BayNode_Count[side & 1];
}

INT16U RackSetting_GetLevelNodeCount(INT08U side)
{
	return Rack.LevelNode_Count[side & 1];
}

//정렬 노드 검사 범위밖이면 0반환하고 에러

INT08U RackSetting_GetBayNode(INT08U side, INT16U idx, INT32S* pos, INT16U* id, INT08U* kind)
{
	side &= 1;

	if(idx >= Rack.BayNode_Count[side])
		return 0;
	*pos = Rack.Alignment_Bay[side][idx].POSITION;
	*id = Rack.Alignment_Bay[side][idx].ID;
	*kind = Rack.Alignment_Bay[side][idx].KIND;

	return 1;
}

INT08U RackSetting_GetLevelNode(INT08U side, INT16U idx, INT32S* pos, INT16U* id, INT08U* kind)
{
	side &= 1;

	if(idx >= Rack.LevelNode_Count[side])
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
} RackExt_t;

static RackExt_t RackExt;

// 금지랙과 포크종류 복사

static INT08U RackSetting_LoadExt(void)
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

	return RackSetting_LoadExt();
}

//두 위치간 거리
static INT32S Abs_Diff(INT32S a, INT32S b)
{
	return (a>b) ? (a-b) : (b-a);
}

//Kind(베이 또는 레벨) 노드 중 Position과 가장 가까운 노드 표기, 거리가 같으면 위치가 작은 쪽, 없으면 0
static INT16U Nearest_ID(const RS_Node_t* a, INT16U cnt, INT32S pos, INT08U kind)
{
	INT16U i;
	INT16U id = 0;
	INT32S d;
	INT32S dmin = 0X7FFFFFFF;

	for(i = 0; i < cnt; i++)
	{
		if(a[i].KIND != kind)
			continue;

		d=Abs_Diff(a[i].POSITION, pos);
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

static INT08U Is_Prohibited(INT08U side, INT16U bay, INT08U level)
{
	INT08U i;
	INT08U cell_row;
	INT08U row;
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
	return Is_Station_Blocked(side, bay, level);	// Vexi 금지랙에 없으면 스테이션이 차지한 칸인지 추가 검사
}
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
	*bay_no = Nearest_ID(Rack.Alignment_Bay[side], Rack.BayNode_Count[side], cur_bay_pos, KIND_BAY);
	*level_no = (INT08U)Nearest_ID(Rack.Alignment_Level[side], Rack.LevelNode_Count[side], cur_level_pos, KIND_LEVEL);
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
INT08U RackSetting_StepBay(INT08U side, INT08U forward, INT32S cur_bay_pos, INT32S margin,
						   INT08U level_no, INT32S* target_pos, INT16U* target_id, INT08U* target_kind)
{
	INT16U i;
	INT16U n;
	const RS_Node_t* a;
	INT08U found = 0;
	INT32S best_pos = 0;
	INT16U best_id = 0;
	INT08U best_kind = KIND_NONE;

	if(!Rack.Ready || !RackExt.Ready)
		return 0;
	side &= 1;
	a = Rack.Alignment_Bay[side];
	n = Rack.BayNode_Count[side];
	for(i=0; i<n; i++)
	{
		if((a[i].KIND != KIND_BAY) && (a[i].KIND != KIND_STATION))
			continue;
		if((a[i].KIND == KIND_BAY) && Is_Prohibited(side, a[i].ID, level_no))
			continue;		// 막힌 베이는 건너뜀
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
// 수동 승강(레벨 이동): 지금 베이 칸 기준으로 다음/이전에 설 위치를 찾음
//   서는 곳 : 막히지 않은 레벨, 스테이션 높이, 수동 승강 시작/끝 위치
//             스테이션 높이가 랙 레벨 높이와 같다는 보장이 없으므로 스테이션도 따로 선다.
//             (기존 Create_Reference_Position 의 승강 순서에는 스테이션이 없었음 -> 새로 추가된 동작)
//             스테이션 높이는 한 곳만: 화물 있음 = 상위치, 화물 없음 = 하위치 (기존 수동 승강 로직과 동일)
//   시작/끝 위치는 Vexi 설정값이고, 두 값이 모두 0이 아닐 때만 넣는다. 범위 알람은 기존 로직이 그대로 판단.
//   offset  : 레벨 위치에 더하는 값 (상위치 offset 또는 하위치 offset). target_pos 에 이미 더해서 돌려줌
//             (스테이션은 자기 상위치/하위치 offset 을 쓰고, 시작/끝 위치는 offset 없이 설정값 그대로)
//   bay_no  : 지금 있는 베이 번호 (금지랙 검사용)
//   has_goods : 1 = 화물 있음 (GOX 센서 감지, m_St.Inv_St[INV_FORK_1].Status1.GoodsFlag_Or_MoveHome), 0 = 없음
// 반환 : 1 = 찾음, 0 = 없음
//   target_level : 레벨이면 레벨 번호, 스테이션이면 St_No, 시작/끝 위치면 0
//   target_kind  : KIND_LEVEL / KIND_STATION / KIND_NONE(= 수동 시작/끝 위치)  (필요 없으면 NULL)
INT08U RackSetting_StepLevel(INT08U side, INT08U forward, INT32S cur_level_pos, INT32S offset, INT32S margin,
							 INT16U bay_no, INT08U has_goods,
							 INT32S* target_pos, INT08U* target_level, INT08U* target_kind)
{
	INT16U i;
	INT16U n;
	const RS_Node_t* a;
	INT08U found = 0;
	INT32S best_pos = 0;
	INT16U best_id = 0;
	INT08U best_kind = KIND_NONE;

	if(!Rack.Ready || !RackExt.Ready)
		return 0;
	side &= 1;
	a = Rack.Alignment_Level[side];
	n = Rack.LevelNode_Count[side];
	for(i=0; i<n; i++)
	{
		if(a[i].KIND == KIND_STATION)
		{
			// 스테이션 높이: 기존 수동 승강(Ctr_Lift_Manual_Pos_Site_N)과 같이
			//   화물이 있으면 상위치(LiftPos + LevelUpOffset)에만, 화물이 없으면 하위치(LiftPos + LevelDnOffset)에만 선다.
			if((a[i].ID == 0) || (a[i].ID > Rack.Station_Count))
				continue;
			Step_Pick(forward, cur_level_pos, margin,
					  Rack.st[a[i].ID - 1].InPosition.LiftPos +
					  (has_goods ? (INT32S)Rack.st[a[i].ID - 1].LevelUpOffset : (INT32S)Rack.st[a[i].ID - 1].LevelDnOffset),
					  a[i].ID, KIND_STATION, &found, &best_pos, &best_id, &best_kind);
			continue;
		}
		if(a[i].KIND != KIND_LEVEL)
			continue;
		if(Is_Prohibited(side, bay_no, (INT08U)a[i].ID))
			continue;		// 막힌 레벨은 건너뜀
		Step_Pick(forward, cur_level_pos, margin, a[i].POSITION + offset, a[i].ID, KIND_LEVEL,
				  &found, &best_pos, &best_id, &best_kind);
	}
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
static INT32S Sdim_Start;							// 6번 칸으로 받은 시작 위치 (유효할 때만 Sdim_StartSet = 1)
static INT08U Sdim_StartSet;

// 입력 가능한 상태인지 (Setup 모드이고 Force 가 아닐 때만)
static INT08U Sdim_Gate(void)
{
	return ((m_St.SRM_Mode.Bit.Setup == 1) && (m_St.SRM_Mode.Bit.Force == 0)) ? 1 : 0;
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

///---------------------------------------------
/// 시험(SIM) 환경 : DEBUG 창에 값을 못 쓰는 상황에서, 값을 쓴 것처럼 점유 값을 코드 표로 넣는다
///---------------------------------------------
//   RACKSETTING_SIM_FOOTPRINT = 1 이고 프로젝트 번호가 A00002(MOVEX_RND, 청라 쇼룸)일 때만 동작한다.
//   - 플래시에 저장된 점유 값은 무시하고 아래 표 값만 쓴다 (표에 없는 스테이션은 점유 없음).
//   - 플래시에는 아무것도 쓰지 않는다 (표 값이 저장되지 않게 DEBUG 창 점유 입력은 막는다).
//   - 끄려면 0 으로. 다른 프로젝트에서는 1 이어도 동작하지 않는다.
#ifndef RACKSETTING_SIM_FOOTPRINT
#define RACKSETTING_SIM_FOOTPRINT		1
#endif

#if RACKSETTING_SIM_FOOTPRINT
typedef struct
{
	INT08U St;			// 스테이션 번호 (1-based)
	INT08U Side;		// 기대하는 쪽 (LEFT / RIGHT). Vexi 포크 부호와 다르면 경고 로그 (값은 바꾸지 않음)
	INT32S TravStart, TravEnd;	// 주행 점유 구간(mm)
	INT32S LiftStart, LiftEnd;	// 승강 점유 구간(mm)
} SimFootprint_t;

// 청라 쇼룸 (A00002) : 스테이션 정위치 +- 300mm
//   St1 : 좌측, 주행 1000 / 승강 1000 (1베이와 겹치지 않음)
//   St2 : 좌측, 랙 맨 끝 쪽 주행 약 26700  (승강 값은 확인 전이라 St1 과 같은 1000 으로 가정)
//   St3 : 우측, St2 와 같은 위치
static const SimFootprint_t SimTbl[] =
{
	{ 1, LEFT,  1000 - 300,  1000 + 300, 1000 - 300, 1000 + 300 },
	{ 2, LEFT,  26700 - 300, 26700 + 300, 1000 - 300, 1000 + 300 },
	{ 3, RIGHT, 26700 - 300, 26700 + 300, 1000 - 300, 1000 + 300 },
};

static INT08U Sim_Active = 0;		// 1 = 시험 점유 값 적용 중

static void Sim_Apply(void)
{
	INT08U k, n;
	INT08U side;

	Sim_Active = 0;
	if(checkFusingString((INT08U*)m_ExtSEnv.mDevice.ProjectID.ProjectNo, (INT08U*)MOVEX_RND, 6) != 0)
		return;		// A00002 가 아니면 동작 안 함
	if(!Rack.Ready)
		return;

	Sim_Active = 1;
	memset(Sdim, 0, sizeof(Sdim));		// 플래시 값은 무시
	for(k=0; k<(sizeof(SimTbl)/sizeof(SimTbl[0])); k++)
	{
		n = SimTbl[k].St;
		if((n == 0) || (n > Rack.Station_Count) || (Rack.st[n - 1].Type == STATION_NOT_USE))
		{
#if RACKSETTING_LOG
			printf("[RackSetting] SIM: St%d is not a Vexi station. Skipped.\r\n", n);
#endif
			continue;
		}
		Sdim[n - 1].TravStart = SimTbl[k].TravStart;
		Sdim[n - 1].TravEnd = SimTbl[k].TravEnd;
		Sdim[n - 1].LiftStart = SimTbl[k].LiftStart;
		Sdim[n - 1].LiftEnd = SimTbl[k].LiftEnd;
		side = (Rack.st[n - 1].ForkDepth < 0) ? LEFT : RIGHT;
#if RACKSETTING_LOG
		printf("[RackSetting] SIM: St%d trav %ld~%ld lift %ld~%ld applied. Vexi side=%s\r\n", n,
			(long)SimTbl[k].TravStart, (long)SimTbl[k].TravEnd, (long)SimTbl[k].LiftStart, (long)SimTbl[k].LiftEnd,
			(side == LEFT) ? "Left" : "Right");
		if(side != SimTbl[k].Side)
			printf("[RackSetting] SIM: WARNING St%d expected %s but Vexi fork sign says %s.\r\n", n,
				(SimTbl[k].Side == LEFT) ? "Left" : "Right", (side == LEFT) ? "Left" : "Right");
#endif
	}
}

// 점유 값 적용 후 막힌 칸 개수를 한 번 출력 (좌/우)
static void Sim_Report(void)
{
#if RACKSETTING_LOG
	INT16U b, l;
	INT16U cnt[2];
	INT08U s;

	if(!Sim_Active || !Rack.Ready)
		return;
	for(s=LEFT; s<=RIGHT; s++)
	{
		cnt[s] = 0;
		for(b=1; b<=Rack.Bay_Count; b++)
		{
			for(l=1; l<=Rack.Level_Count; l++)
			{
				if(Is_Station_Blocked(s, b, (INT08U)l))
					cnt[s]++;
			}
		}
	}
	printf("[RackSetting] SIM: blocked cells Left=%u Right=%u (bay %u x level %u)\r\n",
		(unsigned)cnt[LEFT], (unsigned)cnt[RIGHT], (unsigned)Rack.Bay_Count, (unsigned)Rack.Level_Count);
#endif
}
#endif

// 외부 호출: RackSetting_InitAll() 대신 이 함수를 호출 (부팅, 0x95, 0x99 수신 후)
//   Vexi 복사본을 다시 만든 뒤 저장된 점유 값을 읽어 점유 구간을 다시 계산한다.
//   반환값은 RackSetting_InitAll() 결과 (점유 값 읽기 실패는 반환값에 영향 없음, 점유 없음으로 동작)
INT08U RackSetting_InitFull(void)
{
	INT08U r;

	Sdim_Mode = 0;
	r = RackSetting_InitAll();

	Sdim_LoadFlash();
#if RACKSETTING_SIM_FOOTPRINT
	Sim_Apply();		// A00002 시험 : 플래시 값 대신 코드 표 값을 적용
#endif
	Sdim_BuildRange();
#if RACKSETTING_SIM_FOOTPRINT
	Sim_Report();
#endif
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
		}
	}

	if(index == 4)
	{
		// 1001~1050 : 스테이션 선택 (편집 시작 / 다른 스테이션으로 변경)
		if((value > SDIM_CODE_SELECT) && (value <= (SDIM_CODE_SELECT + MAX_STATION_COUNT)))
		{
			if(!Sdim_Gate())
				return 0;

#if RACKSETTING_SIM_FOOTPRINT
			if(Sim_Active)
			{
				// 시험 값이 플래시에 저장되지 않도록 DEBUG 창 점유 입력은 막는다
#if RACKSETTING_LOG
				printf("[RackSetting] SIM mode: DEBUG footprint input disabled.\r\n");
#endif
				return 1;
			}
#endif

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

///---------------------------------------------
/// 비교 전용 (동작에 쓰지 않음)
///---------------------------------------------

// 기존 사이트 함수(Site_N)가 계산한 PosFork1 번호와, 정렬 배열로 계산한 번호를 비교만 한다.
//   - 크레인 동작에 쓰는 값은 건드리지 않는다(읽기만 하고, 결과는 로그/카운터로만 남김).
//   - 주행/승강이 멈춰 있을 때(정위치 판정 구간)만 비교한다. 이동 중에는 두 방식의 창 크기가 달라 항상 다르게 나온다.
//   - 호출 위치: Check_Travel_Hoist_Position_State() 맨 앞(Bay/Level 을 0으로 만들기 전 = 기존 계산 결과 그대로)
//   - 다를 때만, 그리고 이전에 찍은 것과 다른 조합일 때만 한 번 출력한다.
//   - 끄려면 RACKSETTING_SHADOW_COMPARE 를 0 으로.
#ifndef RACKSETTING_SHADOW_COMPARE
#define RACKSETTING_SHADOW_COMPARE		1
#endif

static INT32U Shadow_Total = 0;		// 비교한 횟수
static INT32U Shadow_Diff = 0;		// 다르게 나온 횟수

void RackSetting_ShadowCompare(void)
{
#if RACKSETTING_SHADOW_COMPARE
	static INT08U last_valid = 0;
	static INT08U last_side, last_old_st, last_new_st, last_old_lv, last_new_lv;
	static INT16U last_old_bay, last_new_bay;

	INT08U side;
	INT32S trav_pos, lift_pos;
	INT32S trav_tol, lift_tol;
	INT08U new_st = 0;
	INT16U new_bay = 0;
	INT08U new_lv = 0;
	INT08U old_st, old_lv;
	INT16U old_bay;

	if(!Rack.Ready)
		return;

	// 이동 중이면 비교하지 않음
	if(m_St.Inv_St[INV_TRAVEL].Status1.MoveFlag || m_St.Inv_St[INV_HOIST].Status1.MoveFlag)
		return;

	// Site_N 이 쓰는 좌/우 구분과 같은 기준
	if((m_pgmEnv.Move_PosFlag == MOVE_POSITION_FORK1_L) ||
	   (m_pgmEnv.Move_PosFlag == MOVE_POSITION_FORK2_L) ||
	   (m_pgmEnv.Move_PosFlag == MOVE_POSITION_NONE))
		side = LEFT;
	else
		side = RIGHT;

	trav_pos = m_St.Inv_St[INV_TRAVEL].Current_Pos;
	lift_pos = m_St.Inv_St[INV_HOIST].Current_Pos;

	// 기존 Site_N 과 같이 수동 주행 범위(±200mm) 밖이면 번호를 안 매기므로 비교 제외
	if((trav_pos < (Rack.Bay_Start - 200)) || (trav_pos > (Rack.Bay_End + 200)))
		return;

	trav_tol = Check_Available_Trav_InPostion_Tolerance() ? (INT32S)m_ExtSEnv2.TravDrive.InPos_Tolerance : DEF_TRAV_IN_POS_OFFSET;
	lift_tol = Check_Available_Lift_InPostion_Tolerance() ? (INT32S)m_ExtSEnv2.LiftDrive.InPos_Tolerance : DEF_LIFT_IN_POS_OFFSET;

	if(!RackSetting_Locate(side, trav_pos, lift_pos, trav_tol, lift_tol, &new_st, &new_bay, &new_lv))
		return;

	old_st = m_St.PosFork1.St_No;
	old_bay = m_St.PosFork1.Bay_No;
	old_lv = m_St.PosFork1.Level_No;

	// 스테이션 위에서는 기존 코드가 베이/레벨을 비워 둘 수 있으므로(0) 스테이션 번호만 비교하고,
	// 스테이션 밖에서는 스테이션 번호 + 베이 + 레벨을 모두 비교한다.
	Shadow_Total++;
	if((old_st == new_st) && ((old_st != 0) || ((old_bay == new_bay) && (old_lv == new_lv))))
		return;

	Shadow_Diff++;

	if(last_valid && (last_side == side) &&
	   (last_old_st == old_st) && (last_new_st == new_st) &&
	   (last_old_bay == old_bay) && (last_new_bay == new_bay) &&
	   (last_old_lv == old_lv) && (last_new_lv == new_lv))
		return;		// 같은 불일치를 반복해서 찍지 않음

	last_valid = 1;
	last_side = side;
	last_old_st = old_st;	last_new_st = new_st;
	last_old_bay = old_bay;	last_new_bay = new_bay;
	last_old_lv = old_lv;	last_new_lv = new_lv;

#if RACKSETTING_LOG
	printf("[RackSetting] SHADOW DIFF side=%d trav=%ld lift=%ld | old St%d Bay%d Lv%d | new St%d Bay%d Lv%d | diff %lu/%lu\r\n",
		side, (long)trav_pos, (long)lift_pos,
		old_st, old_bay, old_lv, new_st, new_bay, new_lv,
		(unsigned long)Shadow_Diff, (unsigned long)Shadow_Total);
#endif
#endif
}
