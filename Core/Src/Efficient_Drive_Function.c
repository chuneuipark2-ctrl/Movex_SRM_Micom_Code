#include "Alarm.h"
#include "fpga.h"
#include "tcpipstack.h"
#include "rtc.h"
#include "upgrade.h"
#include "FlashSST26.h"
#include "ecat.h"
#include "SRM_Parameter.h"
#include "com_hmi.h"
#include "com_udp.h"
#include "User_Define.h"
#include "string.h"

#include "dev_SRM.h"

extern void Set_All_Profile_Scurve(INT08U nInv, INT32S position, INT08U vel_type);

// [NEW] 시그니처 확장
// - nWorkIdx: m_WorkData 타겟/속도 사용 (Inv_St.Target_Pos 의존 제거)
//  - 반환: 위 EFFI_RET_*
//  기존 void Efficient_Drive_Function(INT08U) 에서 확장
//

INT08U Efficient_Drive_Function(INT08U Effi_Drive_Flag,
								INT32S Travel_Target_In,
								INT32S Lift_Target_In,
								INT08U Travel_VelType_In,
								INT08U Lift_VelType_In)
{

	//펑션 컨셉: 최초 목표(Travel, Lift)를 잠그고 지연축 출발시점 푸는 방식으로 가야
	//[NEW] SyncFlag==2(동시출발+동시도착) 전용 스케줄러.
	//Start만 담당. 감속구간/DEC/Dog/Timeout/InPos 완료판정은 기존 Process 유지.

	///====================================
	///  REGION.Start 상위(SRM_Machine_Run_Process) handshake용 반환 값
	///====================================

	/*
	 * *  0: IDLE (Flag=0 처리됨 / 대기)
	 *  *  1: BUSY (이동 Start 스케줄 진행중)
	 *  *  2: DONE (필요 축 Start 완료 → 이후 InPos는 기존 Trav/Lift_Move_Process가 담당)
	 *  *  3: ERROR (Auto_Ctr 실패 등)
	 * */

	enum {
		EFFI_RET_IDLE = 0,
		EFFI_RET_BUSY = 1,
		EFFI_RET_DONE = 2,
		EFFI_RET_ERROR = 3,
	};

	///====================================
	///  REGION.A 함수 내부 전용 타입 / 함수
	///====================================

	typedef enum {
		SCENARIO_IDLE = 0,
		SCENARIO_TRAVEL_ONLY,
		SCENARIO_LIFT_ONLY,
		SCENARIO_TRAV_LEAD,
		SCENARIO_LIFT_LEAD,
		SCENARIO_BOTH_EQUAL,
		SCENARIO_ALREADY_INPOSITION,
	} EffiScenario_t;

    typedef enum{
    	STATE_IDLE=0,
		STATE_PLAN,
		STATE_LEAD_RUN,
		STATE_BOTH_RUN,
		STATE_DONE,
		STATE_ERROR,
    } EffiState_t;

    typedef struct{
    	INT08U Valid;
    	EffiScenario_t Scenario;
    	INT08U Lead_Axis;
    	INT08U Slave_Axis;

		INT08U Travel_Started;
    	INT08U Lift_Started;

    	INT32S Travel_Start_Pos;
    	INT32S Lift_Start_Pos;
    	INT32S Travel_Target;
    	INT32S Lift_Target;

    	INT32S Travel_Distance0;
    	INT32S Lift_Distance0;
    	INT32S Travel_Inposition;
    	INT32S Lift_Inposition;

    	UnitVelocitySTR Travel_Velocity;
    	UnitVelocitySTR Lift_Velocity;

    	INT08U Travel_VelType;//실제 오토 속도 타입 보관(Auto_H/M,L)
    	INT08U Lift_VelType;

    	INT32U t_Travel_ms;
    	INT32U t_Lift_ms;
    	INT32U t_Slave_ms;



    	INT32U Lead_Start_Timer;
    	INT32S Slave_Delay_ms; //Lead Start후 경과 시간으로 slave 해제

    } EffiPlan_t;

	enum{
		EFFI_TIME_MARGIN_MS =100,
		EFFI_EQUAL_TIME_EPS_MS =50,
		EFFI_DEFUALT_INPOS_MM = 3,
	};

	///====================================
	///  REGION.B 정적 상태 선언
	///====================================

	static EffiPlan_t s_Plan;
	static EffiState_t s_State = STATE_IDLE;
	static INT08U s_Prev_Flag = 0; //이전 함수전체 플래스 상태

	///====================================
	///  REGION.C 펑션 로컬 변수 선언
	///====================================

	INT08U Flag_Rise; //플래그 라이징
	INT08U Travel_Velocity_Type;
	INT08U Lift_Velocity_Type;

	INT32S Current_Travel;
	INT32S Current_Lift;
	//INT32S Remain_Lead;

	//INT32S d_acc;
	//INT32S d_dec;
	//INT32S d_cruise;

	//INT32S v_mms;
	//INT32S acc_val;
	//INT32S dec_val;
	//INT32S Distance_Temp;

	//INT32U t_Remain_Lead_ms;
	//double t_acc, t_dec, t_cruise, a_eq;
	INT08U Travel_Ok, Lift_Ok;
	INT32S e;

	INT08U nTrav_Control_Error;
	INT08U nLift_Control_Error;
	INT08U nRet = EFFI_RET_IDLE;

	INT08U Simultaneous_Arrival_Flag = 0; //목적지가 현재위치보다 하강을 해야하는 경우 중에서 Trav Lead더라도 하강을 동시에 시작해서 캐리지가 빠르게 아래로 내려가게함, 그런 상태를 만들거나 안만드는 플래그
	                                      //0이면 Trav Lead 더라도 동시도착, 1이면 하강할때는 캐리지 바로 하강

    /* Vendor별 제어워드 / 속도지령 - Start 할 때마다 다시 갱신*/

	ControlWord_A_t nControlWord;
	MOVKIT_MAC_Control_t nControlWord_1;
	MOVKIT_POS_Control_t nControlWord_2;
	UnitVelocitySTR nCmdVelocity;

	///====================================
	///  REGION.D Flag 판별 조건부
	/// 0 = Abort, 0->1 rising & IDLE -> PLAN
	///====================================

	if(Effi_Drive_Flag == 0)
	{
		//Done 후 handshake : 축 정지 없이 내부만 리셋
		if(s_State == STATE_DONE)
		{
			memset(&s_Plan, 0 , sizeof(s_Plan));
			s_State = STATE_IDLE;
			s_Prev_Flag = 0;
			return EFFI_RET_IDLE;
		}

		if((s_State != STATE_IDLE)||(s_Plan.Travel_Started)||(s_Plan.Lift_Started))
		{
			(void)Auto_Ctr_Travel(0, TRAV_VEL_EMG);
			(void)Auto_Ctr_Lift(0, LIFT_VEL_EMG);
		}

		memset(&s_Plan, 0 , sizeof(s_Plan));
		s_State = STATE_IDLE;
		s_Prev_Flag = 0;
		return EFFI_RET_IDLE;
	}

	if(Effi_Drive_Flag && s_Prev_Flag ==0)
	{
		Flag_Rise = 1;
	}
	else
	{
		Flag_Rise = 0;
	}

	s_Prev_Flag = Effi_Drive_Flag;

	if((s_State== STATE_IDLE) && Flag_Rise) //현재 상태가 휴지상태이고, 플래그가 켜지면 동작
	{
		s_State = STATE_PLAN;
	}

	///====================================
	///  REGION.E 상태머신
	///====================================

	switch(s_State)
	{
	case STATE_IDLE:
		nRet = EFFI_RET_IDLE;
		break;
		/*E-1 PLAN: 상태 Latch + 시나리오 1회 + lead 또는 both + vendor 별 구분*/
	case STATE_PLAN:
		memset(&s_Plan, 0 , sizeof(s_Plan));


		s_Plan.Travel_Inposition = m_ExtSEnv2.TravDrive.InPos_Tolerance;
		s_Plan.Lift_Inposition = m_ExtSEnv2.LiftDrive.InPos_Tolerance;

		if(s_Plan.Travel_Inposition <= 0)
		{
			s_Plan.Travel_Inposition = EFFI_DEFUALT_INPOS_MM; //3mm
		}
		if(s_Plan.Lift_Inposition <= 0)
		{
			s_Plan.Lift_Inposition = EFFI_DEFUALT_INPOS_MM; //3mm
		}

		//s_Plan.Travel_Target = m_St.Inv_St[INV_TRAVEL].Target_Pos; //주행 타겟포지션 래칭
		//s_Plan.Lift_Target = m_St.Inv_St[INV_HOIST].Target_Pos; //승강 타겟포지션 래칭

		s_Plan.Travel_Target = Travel_Target_In; //auto 로직과 동일
		s_Plan.Lift_Target   = Lift_Target_In; //auto 로직과 동일
		Travel_Velocity_Type = Travel_VelType_In; //auto 로직과 동일
		Lift_Velocity_Type   = Lift_VelType_In; //auto 로직과 동일
		s_Plan.Travel_VelType = Travel_Velocity_Type; //auto 로직과 동일
		s_Plan.Lift_VelType   = Lift_Velocity_Type; //auto 로직과 동일

		s_Plan.Travel_Start_Pos = Get_Inverter_CurPosition(INV_TRAVEL);
		s_Plan.Lift_Start_Pos = Get_Inverter_CurPosition(INV_HOIST);

		s_Plan.Travel_Distance0 = s_Plan.Travel_Target - s_Plan.Travel_Start_Pos;

		if(s_Plan.Travel_Distance0 < 0)
		{
			s_Plan.Travel_Distance0 = -s_Plan.Travel_Distance0; //음의 거리값 반전
		}
		// 후진을 할때는 동시도착 Lift Lead더라도 늦게 출발하는걸 허용 하지만, 승강의 경우 Travel Lead 하더라도 캐리지가 높은위치에 떠있다가 동시 도착하는 것은 부당하다 보여짐, 안전상의 이유

		s_Plan.Lift_Distance0 = s_Plan.Lift_Target - s_Plan.Lift_Start_Pos;
		if(s_Plan.Lift_Distance0 < 0)
		{
    		s_Plan.Lift_Distance0 = -s_Plan.Lift_Distance0; //음의 거리값 반전
	    }

    	memcpy(&s_Plan.Travel_Velocity, &m_ExtSEnv2.TravDrive.Vel[Travel_Velocity_Type], sizeof(UnitVelocitySTR));
    	memcpy(&s_Plan.Lift_Velocity, &m_ExtSEnv2.LiftDrive.Vel[Lift_Velocity_Type], sizeof(UnitVelocitySTR));

    	if(s_Plan.Travel_Distance0 > s_Plan.Travel_Inposition)
    	{
    		Set_All_Profile_Scurve(INV_TRAVEL, s_Plan.Travel_Target, Travel_Velocity_Type);
    		s_Plan.t_Travel_ms = (INT32U)m_pgmEnv.Profile[INV_TRAVEL].OperateTime;
    		s_Plan.t_Travel_ms += ((INT32U)DEF_TRAV_MOVE_SYNCTIME_OFFSET);
    	}
    	else
    	{
    		s_Plan.t_Travel_ms = 0;
    	}

       	if (s_Plan.Lift_Distance0 > s_Plan.Lift_Inposition)
        	{
        		Set_All_Profile_Scurve(INV_HOIST, s_Plan.Lift_Target, Lift_Velocity_Type);
        		s_Plan.t_Lift_ms = (INT32U)m_pgmEnv.Profile[INV_HOIST].OperateTime;
        		/* DEF_LIFT_MOVE_SYNC_OFFSET 은 음수(-2000) 가능 → 언더플로 방지 */
        		if ((INT32S)s_Plan.t_Lift_ms + (INT32S)DEF_LIFT_MOVE_SYNC_OFFSET > 0)
        			s_Plan.t_Lift_ms = (INT32U)((INT32S)s_Plan.t_Lift_ms + (INT32S)DEF_LIFT_MOVE_SYNC_OFFSET);
        		else
        			s_Plan.t_Lift_ms = 0;
        	}
        	else
        	{
        		s_Plan.t_Lift_ms = 0;
        	}
    	/* 사다리꼴 시나리오 test
    	// 주행 시간 판정 로직

    	Distance_Temp = s_Plan.Travel_Distance0;
    	v_mms = (INT32S)Calc_Velocity_mpm_mms((INT16S)s_Plan.Travel_Velocity.Spd);
    	acc_val = (INT32S)s_Plan.Travel_Velocity.Acc;
    	dec_val = (INT32S)s_Plan.Travel_Velocity.Dec;

    	if(v_mms <=0)
    	{
    		v_mms = 1;
    	}
    	if(acc_val <=0)
    	{
    		acc_val = 1;
    	}
    	if(dec_val <=0)
    	{
    		dec_val = 1;
    	}
    	if(Distance_Temp ==0)
    	{
    		s_Plan.t_Travel_ms = 0;
    	}
    	else
    	{
    		d_acc = (v_mms * v_mms) / (2 * acc_val);
    		d_dec = (v_mms * v_mms) / (2 * dec_val);

    		if((d_acc + d_dec) >= Distance_Temp)
    		{
    			a_eq = (2.0* (double)acc_val *(double)dec_val) / ((double)acc_val + (double)dec_val);
    			if(a_eq <1.0)
    			{
    				a_eq = 1.0;
    			}
    			s_Plan.t_Travel_ms = (INT32U)((2.0 * sqrt((double)Distance_Temp / a_eq)) * 1000.0);
    		}
    		else
    		{
    			d_cruise = Distance_Temp - d_acc - d_dec;
    			t_acc = (double)v_mms / (double)acc_val;
    			t_dec = (double)v_mms / (double)dec_val;
    			t_cruise = (double)d_cruise / (double)v_mms;
    			s_Plan.t_Travel_ms  = (INT32U)((t_acc + t_dec + t_cruise) * 1000.0);
    		}
    	}


    	// 승강 시간 판정 로직

    	Distance_Temp = s_Plan.Lift_Distance0;
    	v_mms = (INT32S)Calc_Velocity_mpm_mms((INT16S)s_Plan.Lift_Velocity.Spd);
    	acc_val = (INT32S)s_Plan.Lift_Velocity.Acc;
    	dec_val = (INT32S)s_Plan.Lift_Velocity.Dec;

    	if(v_mms <=0)
    	{
    		v_mms = 1;
    	}
    	if(acc_val <=0)
    	{
    		acc_val = 1;
    	}
    	if(dec_val <=0)
    	{
    		dec_val = 1;
    	}
    	if(Distance_Temp ==0)
    	{
    		s_Plan.t_Lift_ms = 0;
    	}
    	else
    	{
    		d_acc = (v_mms * v_mms / (2 * acc_val));
    		d_dec = (v_mms * v_mms / (2 * dec_val));
    		if((d_acc + d_dec) >= Distance_Temp)
    		{
    			a_eq = (2.0 *(double)acc_val * (double)dec_val / ((double)acc_val + (double)dec_val));
    			if (a_eq < 1.0)
    			{
    				a_eq = 1.0;
    			}
    			s_Plan.t_Lift_ms = (INT32U)((2.0 * sqrt((double)Distance_Temp / a_eq)) * 1000.0);
    		}
    		else
    		{
    			d_cruise = Distance_Temp - d_acc - d_dec;
    			t_acc = (double)v_mms / (double)acc_val;
    			t_dec = (double)v_mms / (double)dec_val;
    			t_cruise = (double)d_cruise / (double)v_mms;
    			s_Plan.t_Lift_ms = (INT32U)((t_acc + t_dec + t_cruise) * 1000.0);
    		}
    	}
    	*/

    	// 시나리오 판정

    	// 시나리오 1: 주행과 승강 둘다 인포지션 값일떄
    	if((s_Plan.Travel_Distance0 <= s_Plan.Travel_Inposition) && (s_Plan.Lift_Distance0 <= s_Plan.Lift_Inposition))
    	{
    		s_Plan.Scenario = SCENARIO_ALREADY_INPOSITION;
    		s_Plan.Valid = 1;
    		s_State = STATE_DONE;
    		nRet = EFFI_RET_DONE;
    		break;
    	}
    	// 시나리오 2: 승강만 인포지션 값일떄
    	else if(s_Plan.Lift_Distance0 <= s_Plan.Lift_Inposition)
    	{
    		s_Plan.Scenario = SCENARIO_TRAVEL_ONLY;
    		s_Plan.Lead_Axis = INV_TRAVEL; //선행축
    		s_Plan.Slave_Axis = INV_TRAVEL;
    	}
    	// 시나리오 3: 주행만 인포지션 값일떄
    	else if(s_Plan.Travel_Distance0 <= s_Plan.Travel_Inposition)
    	{
    		s_Plan.Scenario = SCENARIO_LIFT_ONLY;
    		s_Plan.Lead_Axis = INV_HOIST;
    		s_Plan.Slave_Axis = INV_HOIST;
    	}
    	// 시나리오 4: 주행시간이 승강시간보다 크고 그 값이 50msec 초과일때
    	//           2개의 상태로 분기 승강을 할때는 동시도착하나, 하강을 할때는 동시 출발 조건으로 2원화 할수 있게 별도 플래그 규정
    	//           Simultaneous_Arrival_Flag 0이면 동시 도착 1이면 동시출발
    	else if((s_Plan.t_Travel_ms > s_Plan.t_Lift_ms) && (s_Plan.t_Travel_ms - s_Plan.t_Lift_ms) > (INT32U)EFFI_EQUAL_TIME_EPS_MS && (Simultaneous_Arrival_Flag == 0))
    	{
    		s_Plan.Scenario = SCENARIO_TRAV_LEAD; //주행이 먼저 출발, 승강이 나중에 출발
    		s_Plan.Lead_Axis = INV_TRAVEL;
    		s_Plan.Slave_Axis = INV_HOIST;
    		s_Plan.t_Slave_ms = s_Plan.t_Lift_ms; //슬레이브 축에 목적지까지 도착하기 위해 남은시간
    		s_Plan.Slave_Delay_ms = (INT32S)s_Plan.t_Travel_ms - (INT32S)s_Plan.t_Lift_ms; // 승강이 해제되야 되는 딜레이시간 = 주행축의 도착 목저지 까지 남은 시간 - 승강 도착지까지 남은시간
    	}
    	else if((s_Plan.t_Travel_ms > s_Plan.t_Lift_ms) && (s_Plan.t_Travel_ms - s_Plan.t_Lift_ms) > (INT32U)EFFI_EQUAL_TIME_EPS_MS && (Simultaneous_Arrival_Flag == 1))
    	{
    		s_Plan.Scenario = SCENARIO_TRAV_LEAD;
    		s_Plan.Lead_Axis = INV_TRAVEL;
    		s_Plan.Slave_Axis = INV_HOIST;
    		s_Plan.t_Slave_ms = s_Plan.t_Lift_ms; //슬레이브 축에 목적지까지 도착하기 위해 남은시간
            if(s_Plan.Lift_Target - s_Plan.Lift_Start_Pos <= 0) //하강을 하는경우는 거의 동시출발
            {
            s_Plan.Slave_Delay_ms = 0;
            }
            else // 승강을 하는경우는 동시도착
            {
    		s_Plan.Slave_Delay_ms = (INT32S)s_Plan.t_Travel_ms - (INT32S)s_Plan.t_Lift_ms; // 승강이 해제되야 되는 딜레이시간 = 주행축의 도착 목저지 까지 남은 시간 - 승강 도착지까지 남은시간
            }
       }
    	// 시나리오 5: 승강시간이 주행시간보다 크고 그 값이 50msec 초과일때
    	else if((s_Plan.t_Lift_ms > s_Plan.t_Travel_ms) && (s_Plan.t_Lift_ms - s_Plan.t_Travel_ms) > (INT32U)EFFI_EQUAL_TIME_EPS_MS)
    	{
    		s_Plan.Scenario = SCENARIO_LIFT_LEAD; //승강이 먼저 출발, 주행이 나중에 출발
    		s_Plan.Lead_Axis = INV_HOIST;
    		s_Plan.Slave_Axis = INV_TRAVEL;
    		s_Plan.t_Slave_ms = s_Plan.t_Travel_ms; //주행 지연시각
    		s_Plan.Slave_Delay_ms = (INT32S)s_Plan.t_Lift_ms - (INT32S)s_Plan.t_Travel_ms;
    		// [NEW][안전검토] 기존 SyncFlag==1 은 "하강은 항상 동시출발".
    	    //  사이트 정책상 하강 시 주행지연이 금지면, 여기서 BOTH_EQUAL로 강제 가능:
    	    // if (m_WorkData[nWorkIdx].DrvData[INV_HOIST].Move_Dir == LIFT_MOVE_DOWN)
    	    //      → Scenario = BOTH_EQUAL, Slave_Delay_ms = 0;
    	    //
    	}
     	// 시나리오 6: 동시에 도착하는 상황
    	else
    	{
    		s_Plan.Scenario = SCENARIO_BOTH_EQUAL;
    		s_Plan.Lead_Axis = INV_TRAVEL;
    		s_Plan.Slave_Axis = INV_HOIST;
    		s_Plan.Slave_Delay_ms = 0; /* [NEW] */

    		if(s_Plan.t_Travel_ms < s_Plan.t_Lift_ms)
    		{
    			s_Plan.t_Slave_ms = s_Plan.t_Travel_ms; //승강 도착시간이 주행보다 더크면 주행 시간을 지연시간으로 보고
    		}
    		else
    		{
    			s_Plan.t_Slave_ms = s_Plan.t_Lift_ms;   // 승강 도착시간이 주행보다 작거나 같으면 승강시간을 지연시간으로 본다.
    		}
    	}

    	s_Plan.Valid = 1;

    	///====================================
    	///  REGION.E-1a : TRAVEL START (Invertor vendor 별 분기) - 필요한 시나리오만
    	///====================================

    	/* Test Logic
    	if ((s_Plan.Scenario == SCENARIO_TRAVEL_ONLY) ||
    			    (s_Plan.Scenario == SCENARIO_TRAV_LEAD) ||
    			    (s_Plan.Scenario == SCENARIO_BOTH_EQUAL))
    			{
    				nControlWord.W = 0;
    				nControlWord_1.W = 0;
    				nControlWord_2.W = 0;
    				memcpy(&nCmdVelocity, &s_Plan.Travel_Velocity, sizeof(UnitVelocitySTR));

    				if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW)
    				{
    					nControlWord.B.Mode = 2; // INV_MODE_AUTO
    					nControlWord.B.Enable_AppStop = 1;
    					nControlWord.B.Enable_EmgStop = 1;
    					nControlWord.B.Start = 1;
    					Store_SRM_RxPDO(INV_TRAVEL, nControlWord.W, s_Plan.Travel_Target, &nCmdVelocity);
    				}
    				else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_ANTI_SWAY)
    				{
    					nControlWord_1.B.Enable_EmgStop = 1;
    					nControlWord_1.B.Enable_AppStop = 1;
    					nControlWord_1.B.Start = 1;
    					Store_SRM_RxPDO_2(INV_TRAVEL, OP_MODE_ABSOLUTE_POS,
    					                  nControlWord_1.W, s_Plan.Travel_Target, &nCmdVelocity);
    				}
    				else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2)
    				{
    					nControlWord_2.B.Enable_EmgStop = 1;
    					nControlWord_2.B.Enable_AppStop = 1;
    					nControlWord_2.B.Start = 1;
    					Store_SRM_RxPDO_2(INV_TRAVEL, OP_MODE_ABSOLUTE_POS,
    					                  nControlWord_2.W, s_Plan.Travel_Target, &nCmdVelocity);
    				}
    				else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_SYNC_TRAVEL)
    				{
    					nControlWord_1.B.Enable_EmgStop = 1;
    					nControlWord_1.B.Enable_AppStop = 1;
    					nControlWord_1.B.Start = 1;
    					Store_SRM_RxPDO_2(INV_TRAVEL, OP_MODE_ABSOLUTE_POS,
    					                  nControlWord_1.W, s_Plan.Travel_Target, &nCmdVelocity);
    				}
    				s_Plan.Travel_Started = 1;
    			}
    			*/
    	if ((s_Plan.Scenario == SCENARIO_TRAVEL_ONLY) ||
    			    (s_Plan.Scenario == SCENARIO_TRAV_LEAD) ||
    			    (s_Plan.Scenario == SCENARIO_BOTH_EQUAL))
    			{
    				nTrav_Control_Error = Auto_Ctr_Travel(s_Plan.Travel_Target, s_Plan.Travel_VelType);
    				if (nTrav_Control_Error)
    				{
    					s_State = STATE_ERROR;
    					nRet = EFFI_RET_ERROR;
    					break;
    				}
    				s_Plan.Travel_Started = 1;
    			}

    	///====================================
    	///  REGION.E-1b : LIFT START (Invertor vendor 별 분기) - 필요한 시나리오만
    	///====================================

    	/* Test Logic
    	if ((s_Plan.Scenario == SCENARIO_LIFT_ONLY) ||
    			    (s_Plan.Scenario == SCENARIO_LIFT_LEAD) ||
    			    (s_Plan.Scenario == SCENARIO_BOTH_EQUAL))
    			{
    				nControlWord.W = 0;
    				nControlWord_1.W = 0;
    				nControlWord_2.W = 0;
    				memcpy(&nCmdVelocity, &s_Plan.Lift_Velocity, sizeof(UnitVelocitySTR));

    				if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW)
    				{
    					nControlWord.B.Mode = 2; // INV_MODE_AUTO
    					nControlWord.B.Enable_AppStop = 1;
    					nControlWord.B.Enable_EmgStop = 1;
    					nControlWord.B.Start = 1;
    					Store_SRM_RxPDO(INV_HOIST, nControlWord.W, s_Plan.Lift_Target, &nCmdVelocity);
    				}
    				else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_ANTI_SWAY)
    				{
    					nControlWord_1.B.Enable_EmgStop = 1;
    					nControlWord_1.B.Enable_AppStop = 1;
    					nControlWord_1.B.Start = 1;
    					Store_SRM_RxPDO_2(INV_HOIST, OP_MODE_ABSOLUTE_POS,
    					                  nControlWord_1.W, s_Plan.Lift_Target, &nCmdVelocity);
    				}
    				else if ((m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2) ||
    					         (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_SYNC_TRAVEL))
    					{
    						// Lift는 VER2 / SYNC_TRAVEL 둘 다 POS control word 사용 (기존 Auto_Ctr_Lift와 동일)
    						nControlWord_2.B.Enable_EmgStop = 1;
    						nControlWord_2.B.Enable_AppStop = 1;
    						nControlWord_2.B.Start = 1;
    						Store_SRM_RxPDO_2(INV_HOIST, OP_MODE_ABSOLUTE_POS,
    						                  nControlWord_2.W, s_Plan.Lift_Target, &nCmdVelocity);
    					}
    				s_Plan.Lift_Started = 1;
    				}
    	*/

    	if ((s_Plan.Scenario == SCENARIO_LIFT_ONLY) ||
    			    (s_Plan.Scenario == SCENARIO_LIFT_LEAD) ||
    			    (s_Plan.Scenario == SCENARIO_BOTH_EQUAL))
    			{
    				nLift_Control_Error = Auto_Ctr_Lift(s_Plan.Lift_Target, s_Plan.Lift_VelType);
    				if (nLift_Control_Error)
    				{
    					s_State = STATE_ERROR;
    					nRet = EFFI_RET_ERROR;
    					break;
    				}
    				s_Plan.Lift_Started = 1;
    			}

    				// 다음상태 정의

    	if((s_Plan.Scenario == SCENARIO_TRAV_LEAD) || (s_Plan.Scenario == SCENARIO_LIFT_LEAD))
    			{
    				SetTimer1ms(&s_Plan.Lead_Start_Timer); //Lead 시작
    				s_State = STATE_LEAD_RUN;
    			}
    	else
    			{
    				s_State = STATE_BOTH_RUN;
    			}


    	nRet = (s_State == STATE_DONE) ? EFFI_RET_DONE : EFFI_RET_BUSY;

		break;
		///====================================
    	///  REGION.E-2 : LEAD_RUN : Lead 잔여시간 감시 -> slave 벤더별 Start 1회
     	///====================================
	case STATE_LEAD_RUN:
    	if(s_Plan.Valid ==0)
    	{
    		s_State = STATE_IDLE;
    		nRet = EFFI_RET_IDLE;
    		break;
    	}

    	Current_Travel = Get_Inverter_CurPosition(INV_TRAVEL);
    	Current_Lift = Get_Inverter_CurPosition(INV_HOIST);

    	Travel_Ok = 0;
    	Lift_Ok = 0;

    	e = Current_Travel - s_Plan.Travel_Target;

    	if(e < 0)
    	{
    	e = -e;
    	}

    	if(e <= s_Plan.Travel_Inposition)
    	{
    		Travel_Ok = 1;
    	}

    	e = Current_Lift - s_Plan.Lift_Target;

    	if(e < 0)
    	{
    	e = -e;
    	}

    	if(e <= s_Plan.Lift_Inposition)
    	{
    		Lift_Ok = 1;
    	}

/*
    	//Lead 잔여시간
    	if(s_Plan.Lead_Axis == INV_TRAVEL)
    	{
    		Remain_Lead = s_Plan.Travel_Target - Current_Travel;
    		if(Remain_Lead < 0)
    		{
    			Remain_Lead = -Remain_Lead;
    		}
    		Distance_Temp = Remain_Lead;
    		v_mms = (INT32S)Calc_Velocity_mpm_mms((INT16S)s_Plan.Travel_Velocity.Spd);
    		acc_val = (INT32S)s_Plan.Travel_Velocity.Acc;
    		dec_val = (INT32S)s_Plan.Travel_Velocity.Dec;
    	}
    	else
    	{
    		Remain_Lead = s_Plan.Lift_Target - Current_Lift;
    		if(Remain_Lead < 0)
    		{
    			Remain_Lead = -Remain_Lead;
    		}
    		Distance_Temp = Remain_Lead;
    		v_mms = (INT32S)Calc_Velocity_mpm_mms((INT16S)s_Plan.Lift_Velocity.Spd);
    		acc_val = (INT32S)s_Plan.Lift_Velocity.Acc;
    		dec_val = (INT32S)s_Plan.Lift_Velocity.Dec;
    	}
    	if(v_mms <= 0)
    	{
    		v_mms = 1;
    	}
    	if(acc_val <= 0)
    	{
    		acc_val = 1;
    	}
    	if(dec_val <= 0)
    	{
    		dec_val = 1;
    	}

    	if(Distance_Temp == 0)
    	{
    		t_Remain_Lead_ms = 0;
    	}
    	else
    	{
    		d_acc = (v_mms * v_mms) / (2 * acc_val);
    		d_dec = (v_mms * v_mms) / (2 * dec_val);
    		if((d_acc + d_dec) >= Distance_Temp)
    		{
    			a_eq = (2.0 * (double)acc_val * (double)dec_val) / ((double)acc_val + (double)dec_val);
    			if(a_eq < 1.0)
    			{
    				a_eq = 1.0;
    			}
    			t_Remain_Lead_ms = (INT32U)((2.0 * sqrt((double)Distance_Temp / a_eq)) * 1000.0);
    		}
    		else
    		{
    			d_cruise = Distance_Temp - d_acc - d_dec;
    			t_acc = (double)v_mms / (double)acc_val;
    			t_dec = (double)v_mms / (double)dec_val;
    			t_cruise = (double)d_cruise / (double)v_mms;
    			t_Remain_Lead_ms = (INT32U)((t_acc + t_dec + t_cruise) * 1000.0);
    		}
    	}

    	//트리거 or 선도착 보정
    	if((t_Remain_Lead_ms <= (s_Plan.t_Slave_ms + (INT32U)EFFI_TIME_MARGIN_MS)) ||
    			((s_Plan.Scenario == SCENARIO_TRAV_LEAD) && Travel_Ok && (s_Plan.Lift_Started == 0)) ||
				((s_Plan.Scenario == SCENARIO_LIFT_LEAD && Lift_Ok && (s_Plan.Travel_Started == 0))))
    	{
    		//Slave = LIFT Start (vendor)
    		if ((s_Plan.Slave_Axis == INV_HOIST) && (s_Plan.Lift_Started == 0))
    				{
    					nControlWord.W = 0;
    					nControlWord_1.W = 0;
    					nControlWord_2.W = 0;
    					memcpy(&nCmdVelocity, &s_Plan.Lift_Velocity, sizeof(UnitVelocitySTR));

    					if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW)
    					{
    						nControlWord.B.Mode = 2;
    						nControlWord.B.Enable_AppStop = 1;
    						nControlWord.B.Enable_EmgStop = 1;
    						nControlWord.B.Start = 1;
    						Store_SRM_RxPDO(INV_HOIST, nControlWord.W, s_Plan.Lift_Target, &nCmdVelocity);
    					}
    					else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_ANTI_SWAY)
    					{
    						nControlWord_1.B.Enable_EmgStop = 1;
    						nControlWord_1.B.Enable_AppStop = 1;
    						nControlWord_1.B.Start = 1;
    						Store_SRM_RxPDO_2(INV_HOIST, OP_MODE_ABSOLUTE_POS,
    						                  nControlWord_1.W, s_Plan.Lift_Target, &nCmdVelocity);
    					}
    					else if ((m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2) ||
    					         (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_SYNC_TRAVEL))
    					{
    						nControlWord_2.B.Enable_EmgStop = 1;
    						nControlWord_2.B.Enable_AppStop = 1;
    						nControlWord_2.B.Start = 1;
    						Store_SRM_RxPDO_2(INV_HOIST, OP_MODE_ABSOLUTE_POS,
    						                  nControlWord_2.W, s_Plan.Lift_Target, &nCmdVelocity);
    					}
    					s_Plan.Lift_Started = 1;
    				}

    		//Slave = Travel Start (vendor)
    				if ((s_Plan.Slave_Axis == INV_TRAVEL) && (s_Plan.Travel_Started == 0))
    				{
    					nControlWord.W = 0;
    					nControlWord_1.W = 0;
    					nControlWord_2.W = 0;
    					memcpy(&nCmdVelocity, &s_Plan.Travel_Velocity, sizeof(UnitVelocitySTR));

    					if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW)
    					{
    						nControlWord.B.Mode = 2;
    						nControlWord.B.Enable_AppStop = 1;
    						nControlWord.B.Enable_EmgStop = 1;
    						nControlWord.B.Start = 1;
    						Store_SRM_RxPDO(INV_TRAVEL, nControlWord.W, s_Plan.Travel_Target, &nCmdVelocity);
    					}
    					else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_ANTI_SWAY)
    					{
    						nControlWord_1.B.Enable_EmgStop = 1;
    						nControlWord_1.B.Enable_AppStop = 1;
    						nControlWord_1.B.Start = 1;
    						Store_SRM_RxPDO_2(INV_TRAVEL, OP_MODE_ABSOLUTE_POS,
    						                  nControlWord_1.W, s_Plan.Travel_Target, &nCmdVelocity);
    					}
    					else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2)
    					{
    						nControlWord_2.B.Enable_EmgStop = 1;
    						nControlWord_2.B.Enable_AppStop = 1;
    						nControlWord_2.B.Start = 1;
    						Store_SRM_RxPDO_2(INV_TRAVEL, OP_MODE_ABSOLUTE_POS,
    						                  nControlWord_2.W, s_Plan.Travel_Target, &nCmdVelocity);
    					}
    					else if (m_ExtSEnv.Machine.mType.Inverter_Vendor == INV_VENDOR_SEW_VER2_SYNC_TRAVEL)
    					{
    						nControlWord_1.B.Enable_EmgStop = 1;
    						nControlWord_1.B.Enable_AppStop = 1;
    						nControlWord_1.B.Start = 1;
    						Store_SRM_RxPDO_2(INV_TRAVEL, OP_MODE_ABSOLUTE_POS,
    						                  nControlWord_1.W, s_Plan.Travel_Target, &nCmdVelocity);
    					}
    					s_Plan.Travel_Started = 1;
    				}

    				s_State = STATE_BOTH_RUN;
    	}*/


    	{
        		INT32S delay_need = s_Plan.Slave_Delay_ms - (INT32S)EFFI_TIME_MARGIN_MS;
        		INT08U time_ok = 0;
        		INT08U early_ok = 0;
        		if (delay_need < 0) delay_need = 0;
        		if ((INT32S)getCalcTimer1ms(s_Plan.Lead_Start_Timer) >= delay_need)
        			time_ok = 1;
        		if ((s_Plan.Scenario == SCENARIO_TRAV_LEAD) && Travel_Ok && (s_Plan.Lift_Started == 0))
        			early_ok = 1;
        		if ((s_Plan.Scenario == SCENARIO_LIFT_LEAD) && Lift_Ok && (s_Plan.Travel_Started == 0))
        			early_ok = 1;
        		if (time_ok || early_ok)
        		{
        			/* Slave = LIFT Start */
        			if ((s_Plan.Slave_Axis == INV_HOIST) && (s_Plan.Lift_Started == 0))
        			{
        				nLift_Control_Error = Auto_Ctr_Lift(s_Plan.Lift_Target, s_Plan.Lift_VelType);
        				if (nLift_Control_Error)
        				{
        					s_State = STATE_ERROR;
        					nRet = EFFI_RET_ERROR;
        					break;
        				}
        				s_Plan.Lift_Started = 1;
        			}
        			/* Slave = TRAVEL Start */
        			if ((s_Plan.Slave_Axis == INV_TRAVEL) && (s_Plan.Travel_Started == 0))
        			{
        				nTrav_Control_Error = Auto_Ctr_Travel(s_Plan.Travel_Target, s_Plan.Travel_VelType);
        				if (nTrav_Control_Error)
        				{
        					s_State = STATE_ERROR;
        					nRet = EFFI_RET_ERROR;
        					break;
        				}
        				s_Plan.Travel_Started = 1;
        			}
        			/* [NEW] Start 스케줄 완료 → DONE
        			 *  (BOTH_RUN 에서 InPos 기다리지 않음: 기존 Move_Process 와 이중판정 방지)
        			 */
        			s_State = STATE_DONE;
        			nRet = EFFI_RET_DONE;
        			break;
        		}
        	}
        	nRet = EFFI_RET_BUSY;
    		break;
		///====================================
    	///  REGION.E-3 : BOTH_RUN : 두포지션이 모두 인포지션 내부일때
     	///====================================
	case STATE_BOTH_RUN:

		/*
		if(s_Plan.Valid == 0)
		{
			s_State = STATE_IDLE;
			break;
		}

		Current_Travel = Get_Inverter_CurPosition(INV_TRAVEL);
		Current_Lift = Get_Inverter_CurPosition(INV_HOIST);

		Travel_Ok = 0;
		Lift_Ok = 0;

		e = Current_Travel - s_Plan.Travel_Target;
		if(e < 0)
		{
			e = -e;
		}
		if(e <= s_Plan.Travel_Inposition)
		{
			Travel_Ok = 1;
		}
		e = Current_Lift - s_Plan.Lift_Target;
		if(e < 0)
		{
			e = -e;
		}
		if(e <= s_Plan.Lift_Inposition)
		{
			Lift_Ok = 1;
		}

		switch(s_Plan.Scenario)
		{
		case SCENARIO_TRAVEL_ONLY:
			if(Travel_Ok)
				s_State = STATE_DONE;
			break;
		case SCENARIO_LIFT_ONLY:
			if(Lift_Ok)
				s_State = STATE_DONE;
			break;
		default:
			if(Travel_Ok && Lift_Ok)
			{
				s_State = STATE_DONE;
			}
			break;
		}
		*/
		s_State = STATE_DONE;
		nRet = EFFI_RET_DONE;

		break;
		///====================================
    	///  REGION.E-4 : 상태 종료
     	///====================================
	case STATE_DONE:
		/* [NEW] Flag 가 1인 동안 DONE 유지 → 상위가 DONE 보고 Flag=0 할 때까지
		 *  (기존: 즉시 IDLE+memset → 같은 Flag=1 로는 재진입 rising 없음)
		 */
		nRet = EFFI_RET_DONE;
		break;
	case STATE_ERROR: /* [NEW] */
		nRet = EFFI_RET_ERROR;
		break;
	default:
		memset(&s_Plan, 0, sizeof(s_Plan));
		s_State = STATE_IDLE;
		nRet = EFFI_RET_IDLE;
		break;

	}

	return nRet;
}

