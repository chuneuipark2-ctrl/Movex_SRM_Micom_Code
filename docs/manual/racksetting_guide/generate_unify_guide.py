# -*- coding: utf-8 -*-
"""기존 Site_N/Enable vs RackSetting — 판별·포크 기준 대조 해설서 (장수 패딩 없음)"""
from __future__ import annotations
import pathlib

OUT = pathlib.Path(__file__).resolve().parent / "RackSetting_사이트통합해설서.html"

CSS = r"""
@page { size: A4; margin: 14mm 12mm; }
* { box-sizing: border-box; }
body {
  font-family: "Malgun Gothic", "Noto Sans KR", sans-serif;
  font-size: 10pt; line-height: 1.65; color: #1a1a1a;
  max-width: 920px; margin: 0 auto; padding: 16px 18px 36px; word-break: keep-all;
}
h1 { font-size: 17pt; border-bottom: 3px solid #1e3a5f; padding-bottom: 6px; }
h2 { font-size: 12.5pt; margin-top: 22px; color: #0f3d5c; border-left: 5px solid #0e7490;
     padding: 5px 9px; background: #f0f7fa; page-break-before: always; }
h2.nobreak { page-break-before: auto; }
h3 { font-size: 11pt; margin-top: 14px; color: #1e293b; border-bottom: 1px dashed #94a3b8; }
.meta { color: #555; font-size: 9pt; margin-bottom: 8px; }
.box { padding: 8px 11px; margin: 9px 0; border-left: 5px solid #2563eb; background: #eff6ff; border-radius: 0 6px 6px 0; }
.box.g { border-color: #16a34a; background: #f0fdf4; }
.box.w { border-color: #d97706; background: #fffbeb; }
.box.r { border-color: #dc2626; background: #fef2f2; }
table { width: 100%; border-collapse: collapse; margin: 8px 0 11px; font-size: 9pt; }
th { background: #1e3a5f; color: #fff; padding: 5px 6px; text-align: left; }
td { border: 1px solid #cbd5e1; padding: 5px 6px; vertical-align: top; }
tr:nth-child(even) td { background: #f8fafc; }
code { font-family: Consolas, "D2Coding", monospace; font-size: 8.5pt; background: #eef2f6; padding: 1px 3px; border-radius: 3px; }
pre {
  font-family: Consolas, "D2Coding", monospace; font-size: 8pt; line-height: 1.35;
  background: #1e293b; color: #e2e8f0; padding: 9px 11px; border-radius: 6px;
  white-space: pre-wrap; word-break: break-all;
}
.flow {
  border: 2px solid #0e7490; border-radius: 8px; padding: 9px; margin: 9px 0;
  background: #f0fdfa; page-break-inside: avoid;
}
.flow .title { font-weight: 700; color: #0f3d5c; margin-bottom: 5px; font-size: 10pt; }
.fnode {
  display: block; margin: 3px auto; padding: 6px 8px; max-width: 96%;
  border: 1.5px solid #334155; border-radius: 6px; background: #fff; text-align: left; font-size: 8.5pt;
}
.fnode.dec { border-color: #b45309; background: #fffbeb; }
.fnode.ok { border-color: #16a34a; background: #f0fdf4; }
.fnode.bad { border-color: #dc2626; background: #fef2f2; }
.fnode.start { background: #1e3a5f; color: #fff; border-color: #1e3a5f; text-align: center; }
.farrow { text-align: center; color: #0e7490; font-weight: 700; margin: 1px 0; font-size: 9pt; }
.toc a { color: #0e7490; text-decoration: none; font-weight: 600; }
ul.loose li, ol.loose li { margin: 0.28em 0; }
.small { font-size: 8.5pt; color: #475569; }
@media print {
  body { font-size: 9pt; padding: 0; max-width: none; }
  h2 { page-break-before: always; }
  h2.nobreak { page-break-before: auto; }
  .flow, table, pre { page-break-inside: avoid; }
}
"""


def flow(title: str, nodes: list[tuple[str, str]]) -> str:
    parts = [f'<div class="flow"><div class="title">{title}</div>']
    for i, (cls, inner) in enumerate(nodes):
        if i:
            parts.append('<div class="farrow">▼</div>')
        parts.append(f'<div class="fnode {cls}">{inner}</div>')
    parts.append("</div>")
    return "\n".join(parts)


def build() -> str:
    a: list[str] = []
    p = a.append

    p("<!DOCTYPE html><html lang='ko'><head><meta charset='utf-8'>")
    p("<title>기존 vs RackSetting — 노드판별·포크인가 대조</title>")
    p(f"<style>{CSS}</style></head><body>")

    p("<h1 class='nobreak'>기존 방식 vs 현재 방식<br>노드 판별 · 포크 진출 기준 대조</h1>")
    p("<p class='meta'>목적: 무엇이 바뀌었는지, 왜 같은 효과를 낼 수 있는지, "
      "한 펌웨어로 현장을 커버하는 인과, 남는 위험을 코드 기준으로 정리.<br>"
      "스위치 <code>TEST_PCE_RACKSETTING</code> · 본문 <code>RackSetting.c</code> · 호출 <code>dev_SRM.c</code> · 주석 <code>261209_PCE</code><br>"
      "장수 패딩 없음. 문장마다 근거 함수명을 붙인다.</p>")

    p("<h2 class='nobreak'>목차</h2><ol class='toc'>")
    for i, t in enumerate([
        "결론 한 장 — 무엇이 같고 무엇이 다른가",
        "예전 노드(St/Bay/Lv) 판별 기준",
        "예전 포크 진출 인가 기준",
        "현재 노드 판별 기준",
        "현재 포크 진출 인가 기준",
        "대응표 — 예전 조각이 어디로 갔는가",
        "왜 ‘동일 효과’라고 말할 수 있는가 (출력 관점)",
        "왜 한 펌웨어로 여러 현장이 가능한가",
        "주기 호출 FLOW (함수명 고정)",
        "우려사항 · 잠재 문제 · 검증",
    ], 1):
        p(f"<li><a href='#c{i}'>{t}</a></li>")
    p("</ol>")

    # ---- 1 ----
    p("<h2 class='nobreak' id='c1'>1. 결론 한 장 — 무엇이 같고 무엇이 다른가</h2>")
    p("""<div class="box g">
<strong>같은 것(효과)</strong>: 주기마다 <code>m_St.PosFork1.St_No / Bay_No / Level_No</code> 를 채우고,
<code>Position1</code> 정위치 비트를 갱신하며, <code>ForkOut_Left_OK / ForkOut_Right_OK</code> 를 켠다.
상위 자동·수동 운전은 이 비트·번호를 보고 움직인다. 그 <b>출력 슬롯</b>은 예전과 동일하다.
</div>
<div class="box">
<strong>다른 것(구현)</strong>: 예전에는 <code>Project_Site_No</code> 로
<code>Check_Trav_Lift_Position_No_Site_N</code> 과
<code>Check_Fork_Out_Enable_State[_1|_2]</code> 를 <b>골라 붙였다</b>.
지금은 <code>TEST_PCE_RACKSETTING=1</code> 이면 위치는
<code>Check_Trav_Lift_Position_No_RackSetting</code> → <code>RackSetting_Locate</code>,
포크는 <code>RackSetting_CheckForkOutEnable</code> 한 길로 고정하고,
현장 차이는 Vexi/Alignment/점유/금지 데이터와
<code>RackSetting_GetForkPolicy</code> 플래그로만 넣는다.
</div>
<div class="box w">
<strong>대체 가능 조건</strong>: “같은 C 소스 줄”이 아니라
“같은 입력(현재 mm·DI·Vexi)·같은 출력 슬롯”을 만족할 때다.
센서 분기 일부는 축약되어 있으므로 <b>효과가 100% 같다고 단정하지 않는다</b>
(§10 우려사항).
</div>""")

    p("""<table>
<tr><th>질문</th><th>예전 (TEST=0)</th><th>현재 (TEST=1)</th></tr>
<tr>
<td>노드 판별<br>(지금이 몇 번 칸/스테이션인가)</td>
<td><code>s_fpPosition</code> =
<code>Check_Trav_Lift_Position_No_Site_N</code><br>
PosSeq 점번호 + (Site_5는 하드표, Site_8은 런타임 매핑)으로
Bay/Lv/St 계산 후 <code>Travel_Hoist_Position_State</code> 계열로 비트</td>
<td><code>s_fpPosition</code> =
<code>Check_Trav_Lift_Position_No_RackSetting</code><br>
<code>RackSetting_Locate</code> 가 Alignment(Vexi mm)로
St/Bay/Lv → <code>RackSetting_ApplyInPositionBits</code></td>
</tr>
<tr>
<td>포크 뻗는 기준<br>(Left/Right OK)</td>
<td><code>s_fpForkEnable</code> =
<code>Check_Fork_Out_Enable_State</code>
또는 <code>_1</code>(GT) / <code>_2</code>(몰드2)</td>
<td><code>s_fpForkEnable</code> =
<code>RackSetting_CheckForkOutEnable</code><br>
내부: <code>CanForkOut</code>(데이터) +
<code>SensorForkOk</code>(DI) +
<code>GetForkPolicy</code>(GT/몰드 플래그)</td>
</tr>
<tr>
<td>현장마다 달랐던 것</td>
<td>함수 본체·표·포인터 선택</td>
<td>데이터 내용 + 소수 플래그. 함수 본체는 공용</td>
</tr>
</table>""")

    # ---- 2 ----
    p("<h2 id='c2'>2. 예전 노드(St/Bay/Lv) 판별 기준</h2>")
    p("""<h3>2.1 누가 선택되나</h3>
<p><code>Check_Trav_Lift_Postion_State_Proc</code> 초기화에서
<code>Project_Site_No</code>(및 Group/Device)로
<code>s_fpPosition = SITE_POSITION_FUNC(N)</code> 을 고른다.
<code>TEST=0</code> 이면 매크로가 <code>Check_Trav_Lift_Position_No_Site_N</code> 으로 펼쳐진다
(<code>dev_SRM.c</code> <code>SITE_POSITION_FUNC</code> 정의부).</p>""")

    p("""<h3>2.2 Site_5 계열 — 컴파일 타임 하드 표</h3>
<p><code>Check_Trav_Lift_Position_No_Site_5</code> 등은
Device별 <code>nDef_ST_Position_*</code>, <code>nDef_Bay_Start_*</code> 같은
배열을 코드에 박아 두고, PosSeq 이진검색으로 얻은 점번호
(<code>Pos_X_Left</code> 등)를 그 표와 비교해 St/Bay/Lv 를 만든다.
<strong>현장 레이아웃이 바뀌면 C 표를 고치거나 Site 함수를 복제</strong>해야 했다.</p>""")

    p("""<h3>2.3 Site_8 계열 — 런타임 매핑이지만 여전히 ‘사이트 함수’</h3>
<p><code>Check_Trav_Lift_Position_No_Site_8</code> 은 초기화 시
PosSeq mm 과 CellConfig BayPos 를 맞춰 <code>s_Bay_Start_*</code> 를 구하고,
스테이션 TravPos 가 PosSeq 몇 번 점인지 <code>s_Station_Point_L/R[][4]</code> 에 넣는다.
주기에서는:</p>
<ol class="loose">
<li>현재 mm → <code>Travel_Postion_Binary_Search_Left_1</code> /
<code>Lift_Position_Binary_Search_Left_1</code> → PosSeq 인덱스</li>
<li>인덱스가 <code>s_Station_Point_*</code> 와 같으면 <code>St_No</code></li>
<li>Bay = PosSeq인덱스 − Bay시작인덱스 + 1 (클램프)</li>
<li>Level = 승강 PosSeq인덱스 − Lv시작 + 1</li>
<li>이후 정위치 비트는 기존 <code>Check_Travel_Hoist_Position_State</code> 경로</li>
</ol>
<p class="small">Site_8 은 ‘표 숫자’보다 낫지만, 알고리즘·초기화 루프가
Site_5/9/10… 함수마다 복제되어 있다. 새 현장 = 새 Site_N 선택 또는 복제.</p>""")

    p(flow("예전 노드 판별 (TEST=0) — 함수 단위", [
        ("start", "Check_Trav_Lift_Postion_State_Proc → s_fpPosition() 호출"),
        ("", "대상: Check_Trav_Lift_Position_No_Site_N (N=5,8,9,10… Project_Site_No)"),
        ("", "입력: INV_TRAVEL/HOIST Current_Pos, PosSeq_*, CellConfig, StationSet"),
        ("dec", "Site_5? 하드 표 비교 / Site_8? PosSeq↔BayPos 런타임 매핑"),
        ("ok", "출력: m_St.PosFork1.St_No, Bay_No, Level_No, Row_ID"),
        ("", "이어서 Travel_Hoist_Position_State 계열 → Position1 비트"),
    ]))

    p("""<div class="box w">핵심 불편: <b>판별 규칙의 현장 좌표</b>가 C 함수 경계에 묶여 있다.
펌웨어를 현장마다 다르게 고르거나, 같은 트리에 Site_N 을 늘려야 했다.</div>""")

    # ---- 3 ----
    p("<h2 id='c3'>3. 예전 포크 진출 인가 기준</h2>")
    p("""<h3>3.1 포인터 선택</h3>
<table>
<tr><th>조건 (요약)</th><th>s_fpForkEnable</th><th>차이</th></tr>
<tr><td>일반 TP2 등</td><td><code>Check_Fork_Out_Enable_State</code></td><td>기본 DST/끝단/화물</td></tr>
<tr><td>GT LOT1~4 (Site 10/11/15/16)</td>
<td><code>Check_Fork_Out_Enable_State_1</code></td>
<td>deep Fork_PosNo 에서 DST 완화</td></tr>
<tr><td>PCR_MOLD + Device_ID==2</td>
<td><code>Check_Fork_Out_Enable_State_2</code></td>
<td>스테이션 좌진출 강제 OFF</td></tr>
</table>
<p>세 함수는 대부분 같은 구조의 복제본이다. 사이트 차이는 위 두 정책뿐인데
함수 전체를 복사해 포인터만 바꿨다.</p>""")

    p("""<h3>3.2 Enable_State 가 실제로 보는 것 (공통 골격)</h3>
<ol class="loose">
<li>Setup/Force → 좌우 OK</li>
<li><code>St_No &gt; 0</code> 이면 StationSet[i] InPosition ±tol/hys 로
Trav/Lift(상·하 offset) 창을 <b>다시</b> 훑어 좌/우 진출 가능 판정</li>
<li>끝단(<code>ForkLeft3</code>/<code>ForkRight3</code>),
<code>Check_St_ForkOut_DSTx_1</code>, 센터에서 DST DI,
하위치+화물 간섭 등</li>
<li><code>St_No == 0</code>(랙) 이면 랙 쪽 정위치·금지·DST 분기로 Left/Right OK</li>
<li>결과를 <code>m_St.Inv_St[INV_FORK_1].Status1.ForkOut_Left_OK/Right_OK</code> 에 기록</li>
</ol>
<p class="small">즉 예전에도 ‘데이터(StationSet mm)·센서(DI)·정책(GT/몰드)’이 섞여 있었다.
다만 정책이 함수 복제로 표현됐고, 스테이션 인식 mm 검사가 Enable 안에 중복돼 있었다.</p>""")

    p(flow("예전 포크 인가 (TEST=0)", [
        ("start", "주기에서 s_fpForkEnable() 호출"),
        ("dec", "State / State_1 / State_2 중 하나 (Init 때 고정)"),
        ("", "Setup/Force? → 양측 OK 후 return"),
        ("dec", "St_No>0 ? 스테이션 mm 창 재검색 + DST/끝단 : 랙 분기 + DST/금지"),
        ("ok", "출력: ForkOut_Left_OK, ForkOut_Right_OK (+ Impossible 코드)"),
    ]))

    # ---- 4 ----
    p("<h2 id='c4'>4. 현재 노드 판별 기준</h2>")
    p("""<h3>4.1 선택</h3>
<p><code>TEST_PCE_RACKSETTING=1</code> 이면
<code>#define SITE_POSITION_FUNC(n) Check_Trav_Lift_Position_No_RackSetting</code>.
<code>Project_Site_No</code> 숫자와 무관하게 <b>항상 같은 함수</b>가
<code>s_fpPosition</code> 에 들어간다. Site_5~17 본문은 컴파일만 유지(롤백용).</p>""")

    p("""<h3>4.2 판별 절차 (코드 순서)</h3>
<ol class="loose">
<li>부팅/갱신: Vexi BayPos/LvPos/Station InPosition → Alignment 배열
(<code>RackSetting_InitFull</code> 경로, 오름차순·KIND_BAY/LEVEL/STATION)</li>
<li><code>Check_Trav_Lift_Position_No_RackSetting</code>:
수동 범위 밖이면 St/Bay/Lv=0</li>
<li>범위 안이면 side(Move_PosFlag) + 현재 mm + (tol+hys) 로
<code>RackSetting_Locate</code> 호출</li>
<li><code>Locate</code>: Alignment 에서 KIND_BAY/LEVEL <b>최근접 ID</b>,
스테이션은 Trav·Lift(상/하 offset) 창 매칭 → <code>st_no</code></li>
<li>St==0 이면 반대 side 로 Locate 해 스테이션 번호만 보강
(같은 Trav에 좌우 스테이션)</li>
<li><code>m_St.PosFork1</code> 에 St/Bay/Lv 기록 후
<code>RackSetting_ApplyInPositionBits</code>
→ 내부 <code>RackSetting_JudgeInPosition</code> 결과로 Position1 비트</li>
</ol>""")

    p(flow("현재 노드 판별 (TEST=1)", [
        ("start", "s_fpPosition → Check_Trav_Lift_Position_No_RackSetting (dev_SRM.c)"),
        ("", "입력: Current_Pos, Move_PosFlag, Trav/Lift InPos_Tolerance·Hysteresis"),
        ("", "RackSetting_Locate(side, trav, lift, tol+hys, &St,&Bay,&Lv) — RackSetting.c"),
        ("dec", "St==0 ? → Locate(side^1)로 St만 재검색"),
        ("ok", "m_St.PosFork1.St_No / Bay_No / Level_No 기록"),
        ("", "RackSetting_ApplyInPositionBits() → Position1 (JudgeInPosition)"),
    ]))

    p("""<div class="box g">
<strong>예전 대비 대체 인과</strong><br>
예전의 “PosSeq 인덱스 − Bay시작 = Bay번호” 및 “스테이션 점번호 표”
→ 지금의 “Vexi 절대 mm 정렬본에서 최근접/창 매칭”.<br>
둘 다 목표는 같다: <code>PosFork1</code> 에 St/Bay/Lv 를 채운다.
근거 좌표가 PosSeq 간접 인덱스에서 Vexi mm 직접 참조로 바뀌었기 때문에
Site_N 표·함수 복제가 필요 없어진다.
</div>""")

    # ---- 5 ----
    p("<h2 id='c5'>5. 현재 포크 진출 인가 기준</h2>")
    p("""<h3>5.1 선택</h3>
<p>Init 끝에서 <code>TEST=1</code> 이면
<code>s_fpForkEnable = RackSetting_CheckForkOutEnable</code> 로 <b>덮어쓴다</b>
(Site_No 로 고른 State/_1/_2 를 무시). 롤백은 매크로 0 재빌드.</p>""")

    p("""<h3>5.2 한 함수 안의 층 분리</h3>
<table>
<tr><th>층</th><th>함수</th><th>역할</th><th>예전 대응</th></tr>
<tr><td>정책</td><td><code>RackSetting_GetForkPolicy</code></td>
<td>GT → <code>deep_dst_relax</code><br>몰드 Device2 → <code>forbid_left_at_station</code></td>
<td>State_1 / State_2 선택</td></tr>
<tr><td>데이터</td><td><code>RackSetting_CanForkOut</code></td>
<td>Position1 정위치, 금지·점유 칸,
자기 스테이션 점유 허용, 좌진출 금지 플래그</td>
<td>Enable 안의 정위치·금지 일부 + (신규) FROM/TO 점유</td></tr>
<tr><td>센서</td><td><code>RackSetting_SensorForkOk</code></td>
<td>끝단, GT deep DST 완화, DST DI,
화물+하위치, <code>Check_St_ForkOut_DSTx_1</code></td>
<td>Enable 안의 DI 분기 (축약본)</td></tr>
<tr><td>최종</td><td><code>Check_Prohibit_Rack</code> 재확인 후 OK 비트</td>
<td>현재 칸 금지면 좌우 OK 클리어</td>
<td>Enable/금지 검사</td></tr>
</table>""")

    p(flow("현재 포크 인가 (TEST=1) — RackSetting_CheckForkOutEnable", [
        ("start", "s_fpForkEnable → RackSetting_CheckForkOutEnable (RackSetting.c)"),
        ("dec", "Setup/Force? → 양측 OK return / Auto·Manual 아니면 양측 NG"),
        ("", "RackSetting_GetForkPolicy → deep_dst_relax, forbid_left_at_station"),
        ("", "Position1 비트로 좌(Trav+LiftUp|Dn) / 우 후보 결정"),
        ("", "후보마다 RackSetting_CanForkOut(...)  (정위치·점유·금지·좌금지)"),
        ("", "통과 시 RackSetting_SensorForkOk(...)  (끝단·DST·화물·GT deep)"),
        ("", "Check_Prohibit_Rack(현재 St/Bay/Lv) — 금지면 좌우 OK=0"),
        ("ok", "ForkOut_Left_OK / ForkOut_Right_OK 기록"),
    ]))

    p("""<div class="box g">
<strong>예전 대비 대체 인과</strong><br>
State/_1/_2 복붙 → 공통 <code>CheckForkOutEnable</code> + 플래그 2개.<br>
Enable 안 mm 재검색 → 이미 Locate 가 채운 <code>St_No</code> 와 Position1 사용.<br>
금지: Vexi Prohibit. 점유: DEBUG FROM/TO(Sdim) — 예전에 사이트 암묵/부재였던
“스테이션이 가로막는 칸”을 데이터로 명시(효과는 현장 입력에 의존).
</div>""")

    # ---- 6 ----
    p("<h2 id='c6'>6. 대응표 — 예전 조각이 어디로 갔는가</h2>")
    p("""<table>
<tr><th>예전 요소</th><th>현재 위치</th><th>대체 논리 (비약 없이)</th></tr>
<tr>
<td>Site_N 함수 선택</td>
<td><code>SITE_POSITION_FUNC</code> → 항상 RackSetting 위치함수</td>
<td>선택이 필요 없도록 구현을 하나로 고정. Site_No는 표시/롤백용으로 남을 수 있음</td>
</tr>
<tr>
<td>PosSeq 인덱스→Bay/Lv 산식, ST 점표</td>
<td><code>RackSetting_Locate</code> + Alignment</td>
<td>같은 질문(지금 몇 번?)에 답하는 좌표 근거를 Vexi mm 으로 통일</td>
</tr>
<tr>
<td>Travel_Hoist 정위치 비트</td>
<td><code>RackSetting_ApplyInPositionBits</code> /
<code>JudgeInPosition</code></td>
<td>출력 비트 슬롯(Position1) 유지. 창·히스테리시스 철학은 기존 정위치 기준 재사용</td>
</tr>
<tr>
<td>Enable_State</td>
<td><code>CheckForkOutEnable</code> + Sensor + CanForkOut</td>
<td>공통 골격 1벌. 일반 현장 정책 플래그=0</td>
</tr>
<tr>
<td>Enable_State_1 (GT deep)</td>
<td><code>deep_dst_relax</code> in GetForkPolicy → SensorForkOk</td>
<td>함수 복제 대신 분기 한 줄. Group_ID 조건은 예전 포인터 조건과 대응</td>
</tr>
<tr>
<td>Enable_State_2 (몰드2 좌금지)</td>
<td><code>forbid_left_at_station</code> → CanForkOut</td>
<td>Device_ID==2 조건을 플래그로 이전</td>
</tr>
<tr>
<td>(명시 부족) 스테이션 점유 칸</td>
<td>Sdim FROM/TO + <code>JudgeCellBlocked</code></td>
<td>신규 명시 데이터. 예전과 ‘완전 동일’이 아니라 <b>보완</b>. 미입력 시 점유 막힘 없음</td>
</tr>
</table>""")

    # ---- 7 ----
    p("<h2 id='c7'>7. 왜 ‘동일 효과’라고 말할 수 있는가 (출력 관점)</h2>")
    p("""<p>상위 로직이 의존하는 것은 Site 함수 이름이 아니라 아래 출력이다.</p>
<table>
<tr><th>출력</th><th>예전 생산자</th><th>현재 생산자</th><th>동일 효과의 의미</th></tr>
<tr>
<td>St_No, Bay_No, Level_No</td>
<td>Site_N</td>
<td>Locate via RackSetting 위치함수</td>
<td>같은 물리 위치에서 같은 번호가 나오면 명령·표시·금지 조회가 동일하게 동작</td>
</tr>
<tr>
<td>Position1 정위치 비트</td>
<td>Travel_Hoist_Position_State</td>
<td>ApplyInPositionBits</td>
<td>진출·도착 판정이 같은 비트를 봄</td>
</tr>
<tr>
<td>ForkOut_Left/Right_OK</td>
<td>Enable_State/_1/_2</td>
<td>CheckForkOutEnable</td>
<td>포크 모터 진출 허가 인터락이 같은 플래그를 봄</td>
</tr>
</table>""")
    p("""<div class="box">
<strong>동일 효과의 증명 방법 (논리)</strong><br>
1) 동일 Vexi·동일 현재 mm·동일 DI 를 넣고<br>
2) 위 세 출력이 TEST=0 과 TEST=1 에서 일치하면<br>
3) 그 현장·그 순간에 한해 상위 동작은 같다.<br>
전 현장·전 엣지 자동 동일은 <b>가정이지 증명 아님</b> → §10.
</div>""")

    p("""<h3>7.1 현장 차이가 ‘함수’가 아니라 ‘데이터’로 흡수되는 예</h3>
<ul class="loose">
<li>베이 피치·스테이션 mm 이 다른 두 공장: Alignment 내용만 다름. Locate 코드 동일.</li>
<li>GT: GetForkPolicy 가 deep_dst_relax=1. SensorForkOk 의 deep 분기만 활성.</li>
<li>몰드 2호기: forbid_left_at_station=1. CanForkOut 이 스테이션 좌진출 거부.</li>
<li>일반 TP2: 플래그 0. Enable_State 와 같은 층 구조로 OK 산출.</li>
</ul>""")

    # ---- 8 ----
    p("<h2 id='c8'>8. 왜 한 펌웨어로 여러 현장이 가능한가</h2>")
    p("""<p>예전의 ‘현장별 펌웨어/함수’는 사실
<strong>좌표표와 정책 분기를 C에 구워 넣은 결과</strong>였다.
현재는 그 가변부를 런타임 데이터·플래그로 빼고, 불변부만 링킹한다.</p>
<pre>가변(현장): Vexi 티칭 mm, StationSet, Prohibit, (DEBUG) FROM/TO,
            Project Group/Device → GetForkPolicy 플래그
불변(공용): Locate, JudgeInPosition/ApplyInPositionBits,
            CanForkOut, SensorForkOk, CheckForkOutEnable
스위치:     TEST_PCE_RACKSETTING (0=옛 포인터 세계, 1=공용 세계)
</pre>
<p>따라서 “하나의 바이너리”가 여러 현장을 커버한다는 말은
<strong>현장마다 Site_N/Enable 을 다시 컴파일하지 않아도,
그 현장 데이터만 넣으면 같은 알고리즘이 번호를 만들고 OK 비트를 만든다</strong>
는 뜻이다. 하드웨어 DI 맵·통신 프로토콜까지 전부 단일화했다는 뜻이 아니다.</p>""")

    p(flow("한 펌웨어 커버 — 인과만", [
        ("start", "현장 A/B/C 각각 다른 Vexi·금지·(필요시) FROM/TO·Group/Device"),
        ("", "동일 빌드: TEST=1, RackSetting.c 알고리즘 고정"),
        ("", "InitFull → 현장 A/B/C 각자의 Alignment"),
        ("", "Locate / CheckForkOutEnable 은 같은 코드 경로"),
        ("ok", "각 현장의 PosFork1·ForkOut_*_OK 가 그 현장 데이터에 맞게 생성"),
        ("", "예전이면 현장마다 Site_N·Enable 복제본을 골랐어야 함"),
    ]))

    # ---- 9 ----
    p("<h2 id='c9'>9. 주기 호출 FLOW (함수명 고정)</h2>")
    p(flow("TEST=1 한 주기 (위치→정위치비트→포크)", [
        ("start", "Check_Trav_Lift_Postion_State_Proc 주기"),
        ("", "① s_fpPosition() = Check_Trav_Lift_Position_No_RackSetting"),
        ("", " └ RackSetting_Locate → PosFork1.St/Bay/Lv"),
        ("", " └ RackSetting_ApplyInPositionBits → Position1"),
        ("", "② s_fpForkEnable() = RackSetting_CheckForkOutEnable"),
        ("", " └ GetForkPolicy → CanForkOut → SensorForkOk → (Prohibit) → ForkOut_*_OK"),
        ("ok", "상위 Auto/Manual 이 PosFork1·ForkOut 비트 사용 (기존과 동일 슬롯)"),
    ]))
    p(flow("TEST=0 한 주기 (대조)", [
        ("start", "같은 Proc"),
        ("", "① s_fpPosition() = Check_Trav_Lift_Position_No_Site_N"),
        ("", " └ PosSeq 검색 + Site 표/매핑 → PosFork1 → Travel_Hoist 비트"),
        ("", "② s_fpForkEnable() = Enable_State 또는 _1 또는 _2"),
        ("ok", "같은 출력 슬롯. 구현만 사이트 함수"),
    ]))

    # ---- 10 ----
    p("<h2 id='c10'>10. 우려사항 · 잠재 문제 · 검증</h2>")
    p("""<div class="box r">
<strong>바꿨다고 문제가 없는 것은 아니다.</strong>
아래는 설계상 남아 있거나, 실기에서 어긋날 수 있는 지점이다.
</div>""")

    p("""<table>
<tr><th>#</th><th>우려</th><th>왜 생기나</th><th>증상 예</th><th>대응</th></tr>
<tr>
<td>1</td>
<td>SensorForkOk ≠ Enable 전 분기</td>
<td>DI 분기를 축약·재배치함. 모든 Result_Code 경로를 1:1 이식하지 않음</td>
<td>특정 스테이션/더블딥에서만 Fork OK 불일치</td>
<td>현장별 TEST=0/1 대조 로그. 필요 시 Sensor 보강</td>
</tr>
<tr>
<td>2</td>
<td>Locate 번호 ≠ Site_N 번호</td>
<td>근거가 PosSeq 인덱스 산식 vs Vexi 최근접. 티칭 불일치·중복 mm·tol 차이</td>
<td>Bay/St 표시 틀림, 잘못된 칸 금지</td>
<td>InitFull 후 주요 점에서 번호 대조. Vexi·PosSeq 정합</td>
</tr>
<tr>
<td>3</td>
<td>FROM/TO 미입력</td>
<td>점유 막힘은 신규 데이터. 비어 있으면 점유로 안 막힘</td>
<td>스테이션 앞 랙 칸에 진입 가능(예전 암묵 막힘과 다름)</td>
<td>스테이션 있는 현장은 Sdim 필수 입력·스캔 확인</td>
</tr>
<tr>
<td>4</td>
<td>ApplyInPositionBits vs 구 Travel_Hoist</td>
<td>비트 생산자를 교체. 창·이동중 히스테리시스 엣지</td>
<td>정위치 비트 깜빡임, 진출 순간 NG</td>
<td>도착·미세진동 구간에서 Position1 비교</td>
</tr>
<tr>
<td>5</td>
<td>GetForkPolicy 조건 누락</td>
<td>Group/Device 문자열·ID가 예전 Site 선택과 1비트라도 다르면 플래그 오동작</td>
<td>GT인데 deep 완화 안 됨 / 비GT에 완화</td>
<td>ProjectID 로그와 deep/forbid 플래그 출력 확인</td>
</tr>
<tr>
<td>6</td>
<td>Ready==0 구간</td>
<td>Alignment 미준비 시 Locate 실패→번호 0</td>
<td>부팅 직후 짧게 번호 공백</td>
<td>Init 완료 전 자동 진출 금지(기존 머신스테이트) 확인</td>
</tr>
<tr>
<td>7</td>
<td>Row_ID 부여 차이</td>
<td>RackSetting 위치함수의 좌/우 Row 기본값이 Site_N 과 다를 수 있음</td>
<td>더블딥 행 선택 이상</td>
<td>좌우·싱글/더블에서 Row_ID 실측</td>
</tr>
<tr>
<td>8</td>
<td>금지∩점유 연결 뷰</td>
<td>LinkView/CRC 실패 시 점유 무시·알람 등 부분 동작</td>
<td>점유 기대했는데 통과</td>
<td>CRC·Valid(Trav+Lift 둘 다) 점검</td>
</tr>
<tr>
<td>9</td>
<td>TEST 혼동</td>
<td>헤더 기본값·부분 빌드 불일치</td>
<td>고친 줄이 안 탐 / 옛 함수가 돌아감</td>
<td>맵파일·디버그로 s_fp* 실제 심볼 확인</td>
</tr>
</table>""")

    p("""<h3>10.1 최소 검증 체크리스트</h3>
<ol class="loose">
<li>동일 점에서 TEST=0 vs 1: St/Bay/Lv 일치</li>
<li>동일 조건에서 ForkOut_Left/Right_OK 일치 (일반 / GT deep / 몰드2)</li>
<td></td>
<li>금지랙만, 점유만, 둘 다 — Judge·Enable 결과</li>
<li>부팅 직후 Ready 전후 번호</li>
<li>긴급 롤백: TEST=0 빌드가 Site_N/Enable 복귀하는지</li>
</ol>""")
    # fix accidental empty td - rewrite checklist cleanly
    # Actually I left a bad <td></td> in ol - need to fix
    a[-1] = """<h3>10.1 최소 검증 체크리스트</h3>
<ol class="loose">
<li>동일 점에서 TEST=0 vs 1: St/Bay/Lv 일치</li>
<li>동일 조건에서 ForkOut_Left/Right_OK 일치 (일반 / GT deep / 몰드2)</li>
<li>금지랙만, 점유만, 둘 다 — Judge·Enable 결과</li>
<li>부팅 직후 Ready 전후 번호</li>
<li>긴급 롤백: TEST=0 빌드가 Site_N/Enable 복귀하는지</li>
</ol>"""

    p("""<h3>10.2 한 줄 복기</h3>
<pre>노드 판별: Site_N(PosSeq·표)  →  Locate(Alignment mm)     → 같은 PosFork1 번호 슬롯
포크 인가: Enable/_1/_2 복붙 →  CheckForkOutEnable+플래그 → 같은 ForkOut_*_OK 슬롯
한 펌웨어: 현장 차이 = 데이터·플래그. 알고리즘 고정. TEST=0 롤백 유지.
주의:     센서 축약·점유 미입력·번호 불일치 가능성은 남아 있음. 실기 대조 필수.
</pre>
<p class="meta">끝 — docs/manual/racksetting_guide/RackSetting_사이트통합해설서<br>
재생성: py generate_unify_guide.py → Edge print-to-pdf</p>
</body></html>""")
    return "\n".join(a)


def main() -> None:
    html = build()
    OUT.write_text(html, encoding="utf-8", newline="\n")
    print("Wrote", OUT, "bytes", OUT.stat().st_size)


if __name__ == "__main__":
    main()
