# -*- coding: utf-8 -*-
"""RackSetting.c 줄별 해설 HTML/PDF용 문서 생성기"""
from __future__ import annotations
import html
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[3]
SRC = ROOT / "Core" / "Src" / "RackSetting.c"
OUT_DIR = pathlib.Path(__file__).resolve().parent
OUT_HTML = OUT_DIR / "RackSetting_줄별해설서.html"

CSS = r"""
@page { size: A4; margin: 18mm 16mm; }
* { box-sizing: border-box; }
body {
  font-family: "Malgun Gothic", "Noto Sans KR", "Apple SD Gothic Neo", sans-serif;
  font-size: 12.5pt; line-height: 1.85; letter-spacing: 0.02em;
  color: #1a1a1a; max-width: 920px; margin: 0 auto; padding: 24px 28px 80px;
  word-break: keep-all;
}
h1 { font-size: 22pt; border-bottom: 3px solid #1e3a5f; padding-bottom: 12px; }
h2 { font-size: 16.5pt; margin-top: 42px; color: #0f3d5c; border-left: 6px solid #0e7490;
     padding: 6px 12px; background: #f0f7fa; page-break-before: always; }
h2.nobreak { page-break-before: auto; }
h3 { font-size: 13.5pt; margin-top: 26px; color: #1e293b; border-bottom: 1px dashed #94a3b8; }
h4 { font-size: 12pt; margin-top: 18px; color: #334155; }
.meta { color: #555; font-size: 10.5pt; margin-bottom: 18px; }
.box { padding: 12px 16px; margin: 14px 0; border-left: 5px solid #2563eb; background: #eff6ff; border-radius: 0 6px 6px 0; }
.box.g { border-color: #16a34a; background: #f0fdf4; }
.box.w { border-color: #d97706; background: #fffbeb; }
.box.r { border-color: #dc2626; background: #fef2f2; }
table { width: 100%; border-collapse: collapse; margin: 12px 0 20px; font-size: 11pt; }
th { background: #1e3a5f; color: #fff; padding: 8px 10px; text-align: left; }
td { border: 1px solid #cbd5e1; padding: 8px 10px; vertical-align: top; }
tr:nth-child(even) td { background: #f8fafc; }
code { font-family: Consolas, "D2Coding", monospace; font-size: 10.5pt;
       background: #eef2f6; padding: 1px 5px; border-radius: 3px; word-break: break-all; }
.toc a { color: #0e7490; text-decoration: none; font-weight: 600; }
.lineblock { margin: 10px 0 16px; border: 1px solid #e2e8f0; border-radius: 6px; overflow: hidden;
             page-break-inside: avoid; }
.lineblock .src {
  font-family: Consolas, "D2Coding", monospace; font-size: 9.8pt; line-height: 1.45;
  background: #1e293b; color: #e2e8f0; padding: 8px 12px; white-space: pre-wrap; word-break: break-all;
}
.lineblock .src .ln { color: #94a3b8; display: inline-block; min-width: 3.2em; user-select: none; }
.lineblock .why { padding: 10px 14px; background: #fff; font-size: 11.5pt; }
.lineblock .why b { color: #0f3d5c; }
.fn-title { background: #0e7490; color: #fff; padding: 8px 12px; font-weight: 700; font-size: 12pt; }
.sec-banner { background: #1e3a5f; color: #fff; padding: 14px 16px; margin: 28px 0 12px;
              border-radius: 6px; font-size: 13pt; font-weight: 700; page-break-before: always; }
.small { font-size: 10.5pt; color: #475569; }
ul.loose li { margin: 0.45em 0; }
@media print {
  body { font-size: 10.5pt; padding: 0; max-width: none; }
  h2 { page-break-before: always; }
  h2.nobreak { page-break-before: auto; }
  .lineblock { page-break-inside: avoid; }
  a { color: inherit; text-decoration: none; }
}
"""

# (start_line, end_line inclusive) -> explanation. Overlaps: first match in list order for single-line
# Prefer specific ranges. Generator uses: for each line, find best (smallest range containing line) or exact.

RANGE_NOTES: list[tuple[int, int, str]] = []


LINE_OFFSET = 0  # 소스 맨 위 주석이 늘어나면 Ascending_sort_function 기준으로 자동 보정


def N(a: int, b: int, text: str) -> None:
    RANGE_NOTES.append((a + LINE_OFFSET, b + LINE_OFFSET, text.strip()))


def build_notes() -> None:
    global LINE_OFFSET
    RANGE_NOTES.clear()
    # 기준: 예전 파일에서 Ascending_sort_function 이 97번째 줄이었음
    raw_lines = SRC.read_text(encoding="utf-8", errors="replace").splitlines()
    LINE_OFFSET = 0
    for i, line in enumerate(raw_lines, 1):
        if "static INT08U Ascending_sort_function" in line:
            LINE_OFFSET = i - 97
            break

    # ---- header ----
    N(1, 6, "파일 맨 위 주석입니다. 이 파일이 언제 만들어졌고 누가 만들었는지, 그리고 이 파일이 하는 일을 쉬운 말로 적어 둔 부분입니다. 프로그램이 돌아가는 데는 아무 영향이 없습니다. 더 긴 줄별 설명은 docs/manual/racksetting_guide 문서를 보세요.")
    N(9, 9, "문자열을 복사하거나 비우는 함수(memcpy, memset)를 쓰기 위해 표준 라이브러리를 불러옵니다.")
    N(11, 18, "이 장비가 이미 쓰고 있는 설정·상태·통신·플래시 저장 기능을 이 파일에서도 쓰기 위해 다른 헤더를 불러옵니다. "
              "쉽게 말해 ‘다른 방에 있는 도구 상자’를 열어 두는 줄입니다. "
              "관련 파일: User_Define.h(기본 타입), SRM_Parameter.h(장비 설정 구조), dev_SRM.h(공개 함수 선언·스위치), "
              "uart.h(검사값 계산), alarm.h(시간 재기), upgrade.h(문자열 비교), FlashSST26.h(외부 기억장치 읽기/쓰기).")
    N(21, 26, "로그를 켤지 끄는 스위치입니다. 1이면 디버그 포트로 글을 찍고, 0이면 안 찍습니다. "
              "현장에서도 보고 싶어서 예전 디버그 스위치와 분리해 둔 것입니다.")
    N(28, 29, "정렬 배열의 최대 칸 수입니다. 베이만 있는 게 아니라 스테이션도 같이 넣으므로 "
              "‘베이 개수 + 스테이션 개수’만큼 자리가 필요합니다. 레벨도 같습니다.")
    N(31, 36, "왼쪽 랙 / 오른쪽 랙을 숫자로 구분합니다. 0=왼쪽, 1=오른쪽. "
              "포크가 어느 쪽으로 나가는지(부호)에 따라 스테이션도 왼쪽·오른쪽에 나눕니다.")
    N(39, 46, "배열에 들어 있는 ‘점’이 무엇인지 종류를 붙입니다. "
              "없음 / 베이 / 레벨 / 스테이션. 나중에 ‘다음에 설 곳’을 찾을 때 종류를 보고 분기합니다.")
    N(48, 53, "이 모듈 안에서 쓰는 결과 코드입니다. 0=괜찮음, 그 외=설정 이상 또는 배열이 가득 참.")
    N(56, 58, "dev_SRM.h에 적어 둔 종류 숫자와 이 파일의 종류 숫자가 같은지 컴파일할 때 검사합니다. "
              "다르면 빌드가 실패해서, 나중에 수동 함수와 말이 안 맞는 사고를 막습니다.")
    N(60, 67, "정렬 배열의 ‘한 칸’ 모양입니다. "
              "POSITION=위치(mm), ID=번호(베이/레벨/스테이션), KIND=종류, SIDE=왼쪽/오른쪽. "
              "이름이 마음에 안 들면 나중에 바꿔도 되지만, 바꿀 때 GetBayNode 등 꺼내 주는 함수와 "
              "dev_SRM.h 선언도 같이 맞춰야 합니다.")
    N(69, 87, "이 파일의 ‘전체 기억 상자’ 큰 틀입니다. "
              "앞부분은 Vexi에서 받아 온 복사본(베이 수, 레벨 수, 각 정위치, 스테이션 설정, 수동 시작/끝). "
              "뒷부분은 그걸로 만든 오름차순 정렬 배열과 ‘준비 완료’ 깃발(Ready)입니다. "
              "바깥에서는 이 상자를 직접 만지지 않고, RackSetting_ 로 시작하는 함수로만 물어봅니다.")
    N(89, 89, "실제로 메모리에 하나 만들어 둔 전역 상자입니다. static이라 이 파일 밖에서 이름으로는 접근할 수 없습니다.")

    N(92, 94, "여기서부터 ‘Vexi 값을 가져와 정렬 배열을 만드는’ 구간입니다.")
    N(96, 114, "Ascending_sort_function: 정렬된 목록에 새 점을 끼워 넣는 함수입니다. "
               "위치가 작은 쪽이 앞에 오도록, 나보다 큰 점들을 한 칸씩 뒤로 밀고 빈자리에 넣습니다. "
               "같은 위치면 ‘이미 있는 것 뒤’에 들어가게 되어 있습니다(앞을 밀지 않음). "
               "자리가 없으면 ERR_OVERFLOW를 돌려줍니다.")
    N(116, 179, "VEXI_Copy_RackSetting_Load: Vexi(장비에 내려받아 둔 설정)에서 베이/레벨/스테이션/수동 시작끝을 "
               "이 파일 상자(Rack)로 복사합니다. "
               "설정이 비정상이면 Ready를 0으로 두고 에러를 돌려줍니다. "
               "관련: m_ExtSEnv0(랙·셀), m_ExtSEnv1(스테이션), m_ExtSEnv2(수동 운전 범위). "
               "Check_RackEnv_Config / Check_CellEnv_Config / Check_StationEnv_Config 는 원래 프로그램에 있던 "
               "‘설정이 쓸 만한지’ 검사 함수입니다(dev_SRM 쪽).")
    N(120, 120, "복사 시작 전에 ‘아직 준비 안 됨’으로 표시합니다. 중간에 실패해도 예전 Ready가 남아 있으면 위험해서입니다.")
    N(123, 134, "랙/셀/스테이션 설정이 유효한지 각각 확인합니다. 하나라도 실패하면 여기서 끝입니다.")
    N(137, 149, "베이·레벨 개수를 복사하고, 0이거나 허용 최대를 넘으면 실패합니다.")
    N(153, 162, "왼쪽·오른쪽 각각의 베이 정위치(X), 레벨 정위치(Y)를 배열에 넣습니다. 단위는 mm입니다.")
    N(164, 171, "쓰는 스테이션 개수와, 스테이션마다의 설정(정위치, 포크 부호, 상·하 오프셋 등)을 통째로 복사합니다.")
    N(173, 176, "수동으로 갈 수 있는 주행/승강 시작·끝 위치를 복사합니다. 나중에 ‘수동 시작/끝에도 설지’ 판단에 씁니다.")
    N(178, 178, "복사 성공. 아직 정렬 배열은 안 만들었습니다. Build가 이어서 만듭니다.")

    N(181, 234, "Ascending_Sort_Allowing_Duplicates_Function: 복사해 둔 정위치로 ‘왼쪽 주행 줄’, ‘오른쪽 주행 줄’, "
               "‘왼쪽 승강 줄’, ‘오른쪽 승강 줄’ 네 줄을 오름차순으로 만듭니다. "
               "먼저 베이·레벨을 넣고, 그다음 스테이션 정위치(한 점)를 같은 줄에 끼워 넣습니다. "
               "성공하면 Ready=1. "
               "중요: 지금은 스테이션 FROM/TO(점유 구간)는 이 줄에 안 넣습니다. 점유는 나중에 따로 막기만 합니다.")
    N(187, 189, "다시 만들 준비가 안 된 상태로 두고, 노드 개수를 0으로 비웁니다.")
    N(191, 213, "왼쪽·오른쪽 각각에 대해, 베이 전부와 레벨 전부를 정렬 목록에 넣습니다.")
    N(215, 231, "스테이션마다: 포크 부호로 왼쪽/오른쪽을 정한 뒤, "
               "주행 정위치는 주행 줄에, 승강 정위치는 승강 줄에 넣습니다. "
               "(승강 줄에는 상·하 오프셋을 더한 값이 아니라 ‘기본 승강 정위치’만 넣습니다. "
               "수동으로 설 때는 StepLevel이 화물 유무에 따라 상/하를 따로 계산합니다.)")
    N(232, 233, "다 넣었으면 Ready=1. 이제 Locate/Step 등을 쓸 수 있습니다.")

    N(236, 244, "RackSetting_Init: 바깥에서 부를 수 있는 ‘복사+정렬’ 한 번에 하기. "
               "부팅이나 설정 다시 받은 뒤 호출됩니다. "
               "실제로는 InitAll / InitFull이 더 자주 쓰입니다.")
    N(246, 249, "Ready 깃발만 돌려줍니다. 1이면 정렬이 끝난 상태.")
    N(251, 259, "왼쪽/오른쪽 주행 줄·승강 줄에 점이 몇 개인지 알려 줍니다.")
    N(263, 287, "정렬 줄에서 N번째 점의 위치·번호·종류를 꺼내 줍니다. "
               "범위 밖이면 0. 수동 함수나 디버그에서 ‘목록을 하나씩 보고 싶을 때’ 씁니다.")

    N(289, 291, "여기서부터 ‘지금 어디인지 / 다음에 어디로 갈지 / 금지칸인지’ 판정에 쓰는 부분입니다.")
    N(294, 300, "금지랙(쓰지 말라고 Vexi에 적어 둔 칸)과 포크 종류를 따로 복사해 두는 작은 상자입니다.")
    N(306, 321, "VEXI_Copy_ProhibitRackSetting_LoadExt: 금지랙 목록과 포크 종류를 복사합니다. InitAll이 호출합니다.")
    N(325, 336, "RackSetting_InitAll: 정렬 만들고 + 금지랙도 복사. "
               "점유(FROM/TO)까지 읽으려면 InitFull을 써야 합니다.")
    N(338, 342, "두 숫자의 거리(절댓값). 최근접 칸을 찾을 때 씁니다.")
    N(344, 366, "Nearest_ID: 정렬 줄에서 ‘특정 종류(베이 또는 레벨)’만 모아, "
               "지금 위치에 가장 가까운 번호(ID)를 고릅니다. 거리가 같으면 먼저 갱신된 쪽(더 작은 위치 쪽 우선 경향). "
               "없으면 0.")
    N(368, 372, "앞으로 나올 ‘스테이션이 차지한 칸인가’ 함수를 미리 알려 둡니다(아래에서 정의).")
    N(374, 421, "Is_Prohibited: 이 칸(쪽, 베이, 레벨)을 쓰면 안 되는지. "
               "먼저 Vexi 금지랙 규칙을 그대로 흉내 내고, 아니면 스테이션 점유(Is_Station_Blocked)를 봅니다. "
               "행(열) 규칙은 원래 Check_Prohibit_Rack과 같게 맞춰 두었습니다. "
               "관련: 수동 StepBay/StepLevel이 막힌 칸을 건너뛸 때, "
               "그리고(간접적으로) 작업 거절 쪽과 같은 개념을 공유합니다.")
    N(422, 458, "RackSetting_Locate: ‘지금 크레인이 어느 스테이션/베이/레벨 근처인가’ 번호를 냅니다. "
               "베이·레벨은 가장 가까운 정위치 번호. "
               "스테이션은 주행이 정위치 허용거리 안이고, 승강이 상위치 또는 하위치 허용거리 안일 때만 번호. "
               "관련: Check_Trav_Lift_Position_No_RackSetting(dev_SRM.c)이 이 함수로 번호를 채움. "
               "수동 REV_PCE도 ‘지금 레벨’을 알려고 부름. "
               "주의: 막힌 칸을 번호에서 빼는 처리는 아직 없음. 점유 FROM/TO로 ‘스테이션 번호’를 내지는 않음.")
    N(460, 482, "Step_Pick: 수동으로 ‘앞으로/뒤로’ 갈 때, 후보 위치 하나를 보고 "
               "지금까지 고른 것보다 더 알맞은지(방향에 맞고 더 가까운지) 갱신합니다.")
    N(484, 533, "RackSetting_StepBay: 수동 주행에서 다음에 설 X 위치. "
               "후보=막히지 않은 베이 정위치 + 스테이션 주행 정위치 + (설정돼 있으면) 수동 시작/끝. "
               "관련: Ctr_Trav_Manual_Pos_RackSetting_REV_PCE (dev_SRM.c).")
    N(534, 597, "RackSetting_StepLevel: 수동 승강에서 다음에 설 Y 위치. "
               "후보=막히지 않은 레벨(+오프셋) + 스테이션 상 또는 하(화물 유무) + 수동 시작/끝. "
               "관련: Ctr_Lift_Manual_Pos_RackSetting_REV_PCE (dev_SRM.c).")

    N(600, 648, "여기서부터 ‘스테이션이 랙 칸을 얼마나 잡아먹는지’를 "
               "사람이 DEBUG 창에 시작~끝(mm)으로 넣고, 플래시에 저장하고, 그 칸을 금지처럼 다루는 큰 덩어리입니다. "
               "통신 규약은 안 바꾸고, 원래 있던 입력칸(4~7번)만 빌려 씁니다. "
               "연결: com_tml.c의 rxFuncControlReq → RackSetting_FuncCtrl. "
               "금지: Check_Prohibit_Rack 끝에서 IsStationCellRow. "
               "주문 검사 생략 조건에 HasStationBlock.")

    N(650, 657, "점유 저장 블록의 이름표·입력 코드·축 번호·허용 mm·자동 종료 시간(10분) 상수입니다.")
    N(658, 671, "플래시에 저장하는 한 스테이션 분량(시작/끝 주행·승강)과, "
               "전체 블록(이름표+50개+검사값) 모양입니다. 크기가 Reserved를 넘으면 컴파일이 깨지게 검사합니다.")
    N(676, 691, "적용 중 값(Sdim), 편집 중 값(SdimEdit), 계산된 점유 구간(SdimRange), "
               "지금 몇 번 스테이션을 편집 중인지, 타이머, 축/시작 임시값입니다.")
    N(693, 697, "Setup 모드이고 Force가 아닐 때만 편집을 받습니다.")
    N(699, 740, "Cell_Relation: 한 베이(또는 레벨) 칸의 ‘영역’과 스테이션 구간이 "
               "겹치는지 / 딱 닿기만 하는지 / 아무 관계 없는지. "
               "칸 경계=이웃 정위치의 한가운데. 겹치면 침범(1), 닿기만 하면 경고용(2).")
    N(742, 756, "베이 번호·레벨 번호로 Cell_Relation을 부르는 얇은 포장입니다.")
    N(758, 816, "Sdim_BuildRange: 저장된 시작/끝으로 점유 구간을 만들고, "
               "두 축이 다 있어야만 유효. 한 축만 있으면 경고만 하고 점유 없음. "
               "경계에 딱 닿는 칸이 있으면 로그로 알려 줍니다.")
    N(818, 843, "Is_Station_Blocked: 그 칸이 어떤 스테이션 점유에 겹치는지. "
               "주행·승강 둘 다 겹쳐야 막힙니다. 같은 쪽(좌/우)만.")
    N(845, 872, "Sdim_LoadFlash: 외부 기억장치 미러에서 점유 값을 읽습니다. "
               "이름표 없으면 ‘저장된 적 없음’. 검사값 틀리면 에러 코드 남기고 점유 없음.")
    N(874, 903, "Sdim_Save: 편집값을 플래시에 쓰고 적용 구간을 다시 계산합니다. "
               "값이 같으면 플래시를 다시 쓰지 않습니다.")
    N(905, 918, "RackSetting_InitFull: 부팅·설정 다시 받기 후 공식 진입점. "
               "정렬+금지랙 복사 후 점유 읽고 구간 계산. "
               "호출: main.c Load_ExtFlash_Setting 끝, com_tml.c 설정 수신/클리어 여러 곳.")
    N(920, 1090, "RackSetting_FuncCtrl: DEBUG 창 4~7번 칸 입력을 가로챕니다. "
               "4번=스테이션 고르기/끝내기, 5=축 또는 삭제, 6=시작, 7=끝(이때 저장). "
               "처리하면 1을 돌려 com_tml이 원래 switch로 안 가게 합니다. "
               "관련 파일: Core/Src/com_tml.c rxFuncControlReq.")
    N(1092, 1179, "RackSetting_GetStationSpan: 점유 구간 앞뒤로 남아 있는 정상 베이/레벨 번호. "
               "지금은 호출하는 곳이 거의 없지만, 나중에 표시·수동에 쓸 수 있게 만들어 둔 함수입니다.")
    N(1181, 1197, "RackSetting_HasStationBlock: 점유가 하나라도 있으면 1. "
               "‘금지랙 0개면 검사 생략’을 막기 위해 Order/Task 금지 검사 앞에 붙입니다. "
               "관련: Check_Order_Prohibit_Rack, Check_Order_Prohibit_Rack_1, Check_Task_Prohibit_Rack (dev_SRM.c).")
    N(1199, 1212, "RackSetting_IsStationCellRow: 작업 칸의 행 번호로 좌/우를 짐작한 뒤 점유 칸인지. "
               "관련: Check_Prohibit_Rack 끝 (결과 코드 11).")
    N(1214, 1306, "RackSetting_ShadowCompare: 옛 사이트 판정 번호와 새 Locate 번호를 로그만 비교. "
               "동작은 안 바꿈. POSITION_FUNC=1이면 호출 자체가 빠져 있을 수 있음. "
               "관련: Check_Travel_Hoist_Position_State 맨 앞(스위치 0일 때).")


def note_for_line(n: int) -> str | None:
    best = None
    best_span = 10**9
    for a, b, t in RANGE_NOTES:
        if a <= n <= b:
            span = b - a
            if span < best_span:
                best_span = span
                best = t
    return best


SECTION_BANNER_BASE = [
    (1, "0. 파일 머리 · 필요한 도구 불러오기"),
    (28, "1. 왼쪽/오른쪽 · 점의 종류 · 결과 코드"),
    (60, "2. 한 점의 모양 · 전체 기억 상자"),
    (92, "3. 정렬 목록에 끼워 넣기 · Vexi 값 복사 · 정렬 만들기"),
    (236, "4. 바깥에서 부르는 초기화 · 점 꺼내기"),
    (289, "5. 금지랙 복사 · 막힌 칸 · 지금 위치 번호 · 수동 다음 위치"),
    (600, "6. 스테이션 점유(시작~끝) 입력 · 저장 · 칸 막기"),
    (905, "7. 부팅 진입점 · DEBUG 창 입력 처리"),
    (1092, "8. 점유 앞뒤 칸 · 작업 거절용 · 옛 번호와 비교 로그"),
]


def esc(s: str) -> str:
    return html.escape(s, quote=False)


def main() -> None:
    build_notes()
    SECTION_BANNER = [(a + LINE_OFFSET, t) for a, t in SECTION_BANNER_BASE]
    lines = SRC.read_text(encoding="utf-8", errors="replace").splitlines()
    # ensure notes cover
    covered = set()
    for a, b, _ in RANGE_NOTES:
        for i in range(a, b + 1):
            covered.add(i)

    parts: list[str] = []
    parts.append("<!DOCTYPE html><html lang='ko'><head><meta charset='utf-8'>")
    parts.append("<title>MX SRM — RackSetting.c 줄별 해설서 (쉽고 자세히)</title>")
    parts.append(f"<style>{CSS}</style></head><body>")
    parts.append("<h1>MX SRM — RackSetting.c 줄별 해설서</h1>")
    parts.append(
        "<p class='meta'>대상 파일: <code>Core/Src/RackSetting.c</code> "
        f"({len(lines)}줄) · 작성 목적: 코드를 다시 기억하고, 이름을 바꾸거나 덧붙이기 전에 "
        "전체 맥락을 잡기 · 전문 용어는 풀어 씀 · 브라우저에서 인쇄 → PDF 저장</p>"
    )

    # TOC
    parts.append("<h2 class='nobreak' id='toc'>목차</h2><ol class='toc'>")
    parts.append("<li><a href='#p0'>이 문서를 읽는 법</a></li>")
    parts.append("<li><a href='#p1'>이 파일이 하는 일을 한 장으로</a></li>")
    parts.append("<li><a href='#p2'>다른 파일과 어떻게 이어져 있는가 (아주 자세히)</a></li>")
    parts.append("<li><a href='#p2b'>장면별 연결 (전원/DEBUG/표시/수동/자동)</a></li>")
    parts.append("<li><a href='#p2c'>함수마다 누가 부르는가</a></li>")
    parts.append("<li><a href='#p3'>이름표(변수·함수) 쉬운 사전</a></li>")
    parts.append("<li><a href='#p3b'>이름 바꾸기 체크리스트</a></li>")
    parts.append("<li><a href='#p4'>줄 번호 따라가며 읽기 (본문)</a></li>")
    parts.append("<li><a href='#p5'>나중에 손댈 때 주의할 점</a></li>")
    parts.append("</ol>")

    # 긴 서술 장 (읽기 법 / 장면별 / 함수 표 / 이야기)
    base = pathlib.Path(__file__).resolve().parent
    parts.append((base / "extra_chapters.html").read_text(encoding="utf-8"))
    parts.append((base / "story_walkthrough.html").read_text(encoding="utf-8"))

    # Part 1
    parts.append("<h2 id='p1'>1. 이 파일이 하는 일을 한 장으로</h2>")
    parts.append("<div class='box g'><b>한 줄 요약</b><br>"
                 "Vexi에 있는 베이·레벨·스테이션 정위치를 복사해서 "
                 "<b>왼쪽/오른쪽별로 낮은 위치부터 늘어놓은 목록</b>을 만들고, "
                 "그 목록으로 <b>지금 어디인지</b>·<b>수동으로 다음에 어디에 설지</b>를 정합니다. "
                 "추가로, 사람이 스테이션마다 <b>시작~끝 위치</b>를 넣으면 "
                 "그 구간에 걸린 랙 칸을 <b>쓰지 말 칸</b>처럼 다룹니다.</div>")
    parts.append("<p>이 파일만으로 모터를 돌리지는 않습니다. "
                 "‘어디가 맞다 / 다음에 여기로 가라 / 이 칸은 안 된다’는 "
                 "<b>판단 결과</b>를 다른 파일(<code>dev_SRM.c</code>, <code>com_tml.c</code>)이 가져다 씁니다.</p>")
    parts.append("<h3>네 가지 큰 일</h3><ol class='loose'>")
    parts.append("<li><b>복사</b> — 장비 설정 저장소에 있는 값을 이 파일 안으로 가져온다.</li>")
    parts.append("<li><b>줄 세우기</b> — 베이+스테이션(주행), 레벨+스테이션(승강)을 위치 순으로 줄 세운다.</li>")
    parts.append("<li><b>찾아주기</b> — 지금 위치 번호, 수동 다음 정지점.</li>")
    parts.append("<li><b>점유</b> — DEBUG 창으로 받은 시작~끝으로 칸을 막고, 플래시에 남긴다.</li>")
    parts.append("</ol>")
    parts.append("<div class='box w'><b>아직 이 파일이 안 하는 일 (기억용)</b><br>"
                 "① 정위치에 ‘딱 들어왔는지’ 비트 계산의 본진은 아직 <code>dev_SRM.c</code>의 "
                 "옛 함수가 CellConfig 숫자를 직접 보고 있습니다(새 번호만 이 파일).<br>"
                 "② 포크를 내보내도 되는지의 사이트별 함수도 아직 이 파일 밖입니다.<br>"
                 "③ 예전에 쓰던 PosSeq 눈금자 만들기도 부팅 때 다른 함수가 따로 합니다. "
                 "새 번호 판정은 이 파일의 정렬 목록을 씁니다.</div>")

    # Part 2 - project links
    parts.append("<h2 id='p2'>2. 다른 파일과 어떻게 이어져 있는가</h2>")
    parts.append("<p>아래는 ‘누가 누구를 부르는가’를 일상 말로 풀어 쓴 것입니다.</p>")

    parts.append("<h3>2-1. 언제 이 파일이 ‘다시 준비’되는가</h3>")
    parts.append("<table><tr><th>언제</th><th>어디서</th><th>무엇을 부르나</th></tr>")
    parts.append("<tr><td>전원 켠 뒤 설정 로드가 끝날 때</td>"
                 "<td><code>main.c</code> → Load_ExtFlash_Setting 끝</td>"
                 "<td><code>RackSetting_InitFull()</code></td></tr>")
    parts.append("<tr><td>Vexi에서 랙/셀/스테이션/금지랙을 다시 내려준 뒤</td>"
                 "<td><code>com_tml.c</code> 해당 수신 처리 끝</td>"
                 "<td>같은 InitFull</td></tr>")
    parts.append("<tr><td>랙 환경을 지운 뒤</td>"
                 "<td><code>com_tml.c</code> Clear 처리</td>"
                 "<td>같은 InitFull</td></tr>")
    parts.append("</table>")
    parts.append("<p class='small'>InitFull이 하는 순서: 편집 모드 끄기 → 정렬·금지랙 복사 → "
                 "점유값 읽기 → 점유 구간 다시 계산.</p>")

    parts.append("<h3>2-2. DEBUG 창 버튼이 눌렸을 때</h3>")
    parts.append("<div class='box'>사람이 Vexi Developer에서 4~7번 칸에 숫자를 넣고 [제어]를 누름<br>"
                 "→ 통신으로 MCU에 도착<br>"
                 "→ <code>com_tml.c</code>의 <code>rxFuncControlReq</code>가 먼저 "
                 "<code>RackSetting_FuncCtrl</code>을 부름<br>"
                 "→ 이 파일이 ‘내가 처리할 입력’이면 1을 돌려주고, "
                 "원래 있던 비밀번호/브레이크 처리로 안 넘어가게 막음<br>"
                 "→ 아니면 0을 돌려 원래 처리가 그대로 동작 (예: 9300 위치제어)</div>")

    parts.append("<h3>2-3. 화면에 ‘지금 몇 베이/스테이션’이 찍히는 경로</h3>")
    parts.append("<ol class='loose'>")
    parts.append("<li>주기적으로 <code>Check_Trav_Lift_Postion_State_Proc</code> (<code>dev_SRM.c</code>)가 돌아감.</li>")
    parts.append("<li>스위치가 켜져 있으면 "
                 "<code>Check_Trav_Lift_Position_No_RackSetting</code>이 선택됨.</li>")
    parts.append("<li>그 함수가 <code>RackSetting_Locate</code>로 번호(St/Bay/Lv)를 구함.</li>")
    parts.append("<li>그다음 옛 함수 <code>Check_Travel_Hoist_Position_State</code>가 "
                 "‘정위치 비트’(도착했는지, 상인지 하인지)를 채움. "
                 "이 단계는 아직 이 파일이 아니라 CellConfig 숫자를 직접 봄.</li>")
    parts.append("</ol>")

    parts.append("<h3>2-4. 수동으로 조그할 때</h3>")
    parts.append("<p>스위치 <code>RACKSETTING_MANUAL_FUNC=1</code>이면 "
                 "<code>Ctr_Trav_Manual_Pos_RackSetting_REV_PCE</code> / "
                 "<code>Ctr_Lift_Manual_Pos_RackSetting_REV_PCE</code>가 선택됩니다. "
                 "이 둘이 <code>StepBay</code> / <code>StepLevel</code>에게 "
                 "‘다음 정지 mm’를 물어봅니다. "
                 "모터에 목표를 넣는 동작·알람은 여전히 <code>dev_SRM.c</code> 안 원본 골격입니다.</p>")

    parts.append("<h3>2-5. 자동/반자동 ‘이 칸으로 집어/놔’ 일이 들어올 때</h3>")
    parts.append("<p>일의 출발 칸·도착 칸을 From / To라고 부릅니다. "
                 "일을 받기 전에 <code>Check_Order_Prohibit_Rack</code> 계열이 "
                 "‘금지된 칸이냐’를 봅니다. "
                 "그 검사 안에서 원래 금지랙을 본 뒤, "
                 "<code>RackSetting_IsStationCellRow</code>로 "
                 "‘스테이션이 잡아먹은 칸이냐’를 추가합니다. "
                 "막혔으면 거절(코드 11). "
                 "금지랙이 0개여도 점유가 있으면 검사를 생략하지 않도록 "
                 "<code>HasStationBlock</code>을 같이 봅니다.</p>")

    parts.append("<h3>2-6. 선언은 어디에 있나</h3>")
    parts.append("<p>이 파일에는 <code>.h</code>가 따로 없어서, "
                 "바깥에서 부르는 함수 이름은 <code>Core/Inc/dev_SRM.h</code>에 적혀 있습니다. "
                 "스위치 <code>RACKSETTING_MANUAL_FUNC</code>, "
                 "<code>RACKSETTING_POSITION_FUNC</code>도 그 헤더에 있습니다.</p>")

    parts.append("<h3>2-7. 관계도 (글)</h3>")
    parts.append("<pre style='background:#f8fafc;border:1px solid #cbd5e1;padding:14px;font-size:10pt;line-height:1.6'>"
                 "Vexi 설정/티칭 ──Flash──► m_ExtSEnv0/1/2\n"
                 "                              │\n"
                 "              RackSetting_InitFull (이 파일)\n"
                 "                     │\n"
                 "         ┌───────────┼───────────┐\n"
                 "         ▼           ▼           ▼\n"
                 "     정렬 목록    금지랙복사    점유구간\n"
                 "         │           │           │\n"
                 "    Locate/Step   Is_Prohibited  Is_Station_Blocked\n"
                 "         │                \\     /\n"
                 "         ▼                 \\   /\n"
                 "  위치번호/수동정지          칸 막힘\n"
                 "         │                   │\n"
                 "    dev_SRM.c            Check_Prohibit*\n"
                 "    (표시·조그·비트)      (일 거절)\n"
                 "\n"
                 "DEBUG 4~7칸 ──com_tml──► FuncCtrl ──► 플래시 점유 저장\n"
                 "</pre>")

    # Part 3 dictionary
    parts.append("<h2 id='p3'>3. 이름표 쉬운 사전 (나중에 이름 바꿀 때 참고)</h2>")
    parts.append("<div class='box w'>이름을 바꾸면 <b>이 파일 + dev_SRM.h + 부르는 쪽(dev_SRM.c, com_tml.c)</b>을 "
                 "같이 고쳐야 합니다. 아래 ‘쉬운 별명’은 문서용입니다.</div>")
    parts.append("<table><tr><th>지금 이름</th><th>쉬운 별명</th><th>무엇?</th></tr>")
    rows = [
        ("Rack", "랙상자", "이 파일의 메인 기억. 복사본+정렬목록+Ready"),
        ("RackExt", "금지상자", "금지랙 목록+포크종류 복사"),
        ("RS_Node_t", "줄의자", "정렬 목록의 한 칸(위치·번호·종류·쪽)"),
        ("Alignment_Bay", "주행줄", "왼쪽/오른쪽 주행 방향 정렬 목록"),
        ("Alignment_Level", "승강줄", "왼쪽/오른쪽 승강 방향 정렬 목록"),
        ("Ready", "준비깃발", "1이면 Locate/Step 사용 가능"),
        ("KIND_BAY/LEVEL/STATION", "점종류", "베이/레벨/스테이션"),
        ("Sdim / SdimEdit", "점유값/편집값", "저장된 시작끝 / 편집 중인 시작끝"),
        ("SdimRange", "점유구간", "작은값~큰값으로 정리된 적용 구간"),
        ("Sdim_Mode", "편집중번호", "0=안함, 1~50=그 스테이션 편집 중"),
        ("Ascending_sort_function", "끼워넣기", "정렬 유지하며 목록에 추가"),
        ("Nearest_ID", "가장가까운번호", "지금 mm에 가까운 베이/레벨 번호"),
        ("Is_Prohibited", "쓰면안됨?", "금지랙 또는 점유"),
        ("Is_Station_Blocked", "점유칸?", "스테이션 시작끝과 칸이 겹침"),
        ("Locate", "지금어디", "St/Bay/Lv 번호"),
        ("StepBay/StepLevel", "다음정지", "수동 다음 mm"),
        ("FuncCtrl", "입력가로채기", "DEBUG 4~7번 처리"),
        ("InitFull", "전부다시준비", "부팅·재설정 진입점"),
        ("HasStationBlock", "점유있냐", "Order 검사 생략 막기"),
        ("IsStationCellRow", "그칸점유냐", "Prohibit에 붙는 점유 검사"),
        ("GetStationSpan", "점유옆칸", "점유 앞뒤 정상 베이/레벨"),
        ("ShadowCompare", "번호비교로그", "옛번호 vs 새번호, 동작 무관"),
        ("Cell_Relation", "칸과구간관계", "겹침/닿음/없음"),
    ]
    for a, b, c in rows:
        parts.append(f"<tr><td><code>{esc(a)}</code></td><td>{esc(b)}</td><td>{esc(c)}</td></tr>")
    parts.append("</table>")

    # Part 4 line by line
    parts.append("<h2 id='p4'>4. 줄 번호 따라가며 읽기</h2>")
    parts.append("<p>아래는 <b>실제 소스 한 줄</b>과 <b>그 줄(또는 그 덩어리)이 하는 일</b>입니다. "
                 "같은 설명이 이어지는 줄은 묶어서 한 번만 길게 적고, "
                 "묶인 줄 번호 범위를 제목에 표시합니다. "
                 "빈 줄·단독 중괄호는 짧게만 적습니다.</p>")

    # Group consecutive lines that share the same note (by exact note text from best match)
    i = 0
    nlines = len(lines)
    banner_idx = 0
    while i < nlines:
        lineno = i + 1
        # section banner
        while banner_idx < len(SECTION_BANNER) and SECTION_BANNER[banner_idx][0] == lineno:
            parts.append(f"<div class='sec-banner'>{esc(SECTION_BANNER[banner_idx][1])}</div>")
            banner_idx += 1
        while banner_idx < len(SECTION_BANNER) and SECTION_BANNER[banner_idx][0] < lineno:
            banner_idx += 1
        if banner_idx < len(SECTION_BANNER) and SECTION_BANNER[banner_idx][0] == lineno:
            parts.append(f"<div class='sec-banner'>{esc(SECTION_BANNER[banner_idx][1])}</div>")
            banner_idx += 1

        note = note_for_line(lineno)
        raw = lines[i]
        # extend group while same note and not hitting next banner
        j = i + 1
        next_banner = SECTION_BANNER[banner_idx][0] if banner_idx < len(SECTION_BANNER) else 10**9
        while j < nlines and (j + 1) < next_banner:
            n2 = note_for_line(j + 1)
            if n2 != note:
                break
            # keep groups from becoming huge visual walls: max 40 lines
            if (j - i) >= 6:
                break
            j += 1

        a, b = i + 1, j
        parts.append("<div class='lineblock'>")
        if a == b:
            title = f"줄 {a}"
        else:
            title = f"줄 {a} ~ {b}"
        # detect function def
        m = re.match(r"^(?:static\s+)?(?:INT\d+[US]|void)\s+(\w+)\s*\(", raw.strip())
        if m and a == b:
            parts.append(f"<div class='fn-title'>함수 · {esc(m.group(1))} · {title}</div>")
        else:
            parts.append(f"<div class='fn-title' style='background:#334155'>{esc(title)}</div>")

        parts.append("<div class='src'>")
        for k in range(i, j):
            parts.append(f"<span class='ln'>{k+1:4d}</span> {esc(lines[k])}\n")
        parts.append("</div>")

        parts.append("<div class='why'>")
        if note:
            parts.append(f"<b>설명</b><br>{esc(note)}")
        else:
            # fallback short
            s = raw.strip()
            if s == "" or s == "{" or s == "}" or s == "};":
                parts.append("<b>설명</b><br>블록을 열고 닫거나 빈 줄입니다. 동작은 없습니다.")
            elif s.startswith("//") or s.startswith("/*") or s.startswith("*"):
                parts.append("<b>설명</b><br>사람을 위한 메모(주석)입니다. 실행되지 않습니다.")
            elif s.startswith("#"):
                parts.append("<b>설명</b><br>컴파일할 때만 보는 지시(조건부 컴파일·매크로)입니다.")
            else:
                parts.append("<b>설명</b><br>위·아래 줄과 이어지는 실행 코드입니다. "
                             "같은 함수 설명을 함께 읽으면 이해가 쉽습니다.")
        parts.append("</div></div>")
        i = j

    # Part 5
    parts.append("<h2 id='p5'>5. 나중에 손댈 때 주의할 점</h2>")
    parts.append("<ol class='loose'>")
    parts.append("<li>정렬 목록에는 지금 <b>스테이션 정위치 한 점</b>만 들어 있습니다. "
                 "시작~끝(점유)은 <b>칸 막기</b>에만 쓰입니다. "
                 "둘을 한 줄로 합치는 설계는 아직 다음 단계입니다.</li>")
    parts.append("<li><code>Ready==0</code>이면 Locate/Step은 실패(0)합니다. "
                 "부팅 직후·재설정 중 짧은 순간에 번호가 비는 이유가 될 수 있습니다.</li>")
    parts.append("<li>이름을 바꿀 계획이면 먼저 <code>dev_SRM.h</code> 공개 목록과 "
                 "GREP으로 호출 위치를 모두 찾으세요.</li>")
    parts.append("<li>정위치 비트·포크 인가·PosSeq는 이 파일 밖에 더 있습니다. "
                 "이 해설서 다음 단계로 그쪽을 이어서 쓰면 됩니다.</li>")
    parts.append("<li>롤백 참고 커밋: <code>957de58</code> (위치 판정 스위치 넣기 전 스냅샷 계열).</li>")
    parts.append("</ol>")
    parts.append("<p class='meta'>끝. 인쇄 시 Chrome/Edge → 인쇄 → ‘PDF로 저장’. "
                 "여백 기본, 배경 그래픽 켜기를 권장합니다.</p>")
    parts.append("</body></html>")

    OUT_HTML.write_text("".join(parts), encoding="utf-8")
    print(f"Wrote {OUT_HTML} lines_src={nlines} uncovered≈{nlines - len(covered & set(range(1, nlines+1)))}")


if __name__ == "__main__":
    main()
