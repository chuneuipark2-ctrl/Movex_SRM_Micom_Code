# -*- coding: utf-8 -*-
"""TEST_PCE_RACKSETTING 운용 해설서 — 워크플로·기존대비·DEBUG 중심 (분량 패딩 없음)"""
from __future__ import annotations
import pathlib

OUT = pathlib.Path(__file__).resolve().parent / "RackSetting_PCE운용해설서.html"

CSS = r"""
@page { size: A4; margin: 16mm 14mm; }
* { box-sizing: border-box; }
body {
  font-family: "Malgun Gothic", "Noto Sans KR", sans-serif;
  font-size: 11pt; line-height: 1.7; color: #1a1a1a;
  max-width: 900px; margin: 0 auto; padding: 20px 24px 48px; word-break: keep-all;
}
h1 { font-size: 20pt; border-bottom: 3px solid #1e3a5f; padding-bottom: 8px; }
h2 { font-size: 14.5pt; margin-top: 28px; color: #0f3d5c; border-left: 6px solid #0e7490;
     padding: 6px 12px; background: #f0f7fa; page-break-before: always; }
h2.nobreak { page-break-before: auto; }
h3 { font-size: 12pt; margin-top: 18px; color: #1e293b; border-bottom: 1px dashed #94a3b8; }
.meta { color: #555; font-size: 10pt; margin-bottom: 12px; }
.box { padding: 10px 14px; margin: 12px 0; border-left: 5px solid #2563eb; background: #eff6ff; border-radius: 0 6px 6px 0; }
.box.g { border-color: #16a34a; background: #f0fdf4; }
.box.w { border-color: #d97706; background: #fffbeb; }
.box.r { border-color: #dc2626; background: #fef2f2; }
table { width: 100%; border-collapse: collapse; margin: 10px 0 14px; font-size: 10pt; }
th { background: #1e3a5f; color: #fff; padding: 7px 8px; text-align: left; }
td { border: 1px solid #cbd5e1; padding: 7px 8px; vertical-align: top; }
tr:nth-child(even) td { background: #f8fafc; }
code { font-family: Consolas, "D2Coding", monospace; font-size: 9.5pt;
  background: #eef2f6; padding: 1px 4px; border-radius: 3px; }
pre {
  font-family: Consolas, "D2Coding", monospace; font-size: 9pt; line-height: 1.4;
  background: #1e293b; color: #e2e8f0; padding: 12px 14px; border-radius: 6px;
  white-space: pre-wrap; word-break: break-all;
}
.flow {
  border: 2px solid #0e7490; border-radius: 8px; padding: 12px; margin: 12px 0;
  background: #f0fdfa; page-break-inside: avoid;
}
.flow .title { font-weight: 700; color: #0f3d5c; margin-bottom: 8px; }
.fnode {
  display: block; margin: 5px auto; padding: 7px 10px; max-width: 94%;
  border: 1.5px solid #334155; border-radius: 6px; background: #fff; text-align: center; font-size: 10pt;
}
.fnode.dec { border-color: #b45309; background: #fffbeb; }
.fnode.ok { border-color: #16a34a; background: #f0fdf4; }
.fnode.bad { border-color: #dc2626; background: #fef2f2; }
.fnode.start { background: #1e3a5f; color: #fff; border-color: #1e3a5f; }
.farrow { text-align: center; color: #0e7490; font-weight: 700; margin: 1px 0; }
.toc a { color: #0e7490; text-decoration: none; font-weight: 600; }
ul.loose li { margin: 0.35em 0; }
.small { font-size: 9.5pt; color: #475569; }
@media print {
  body { font-size: 10pt; padding: 0; max-width: none; }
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
    p("<title>RackSetting PCE 운용 해설서</title>")
    p(f"<style>{CSS}</style></head><body>")

    p("<h1 class='nobreak'>RackSetting / TEST_PCE_RACKSETTING<br>운용 해설서</h1>")
    p("<p class='meta'>2026-03-09 · 워크플로 · 기존함수 대비 · DEBUG 기입 · 목적 달성 판정<br>"
      "재생성: <code>py -3 generate_pce_ops_guide.py</code></p>")

    p("""<div class="box g">
<strong>스위치</strong><br>
<code>TEST_PCE_RACKSETTING = 0</code> → 기존 Site / Enable / Travel_Hoist 그대로<br>
<code>TEST_PCE_RACKSETTING = 1</code> → RackSetting 신규 경로 (본문은 <b>호출만</b>, 로직은 <code>RackSetting.c</code>)
</div>""")

    p("<h2 class='nobreak'>목차</h2><ol class='toc'>")
    for i, t in enumerate([
        "이 채팅의 원래 목적과 달성 여부",
        "전체 워크플로 (0 vs 1)",
        "기존 함수 대비 무엇이 바뀌나",
        "정위치·포크 내부 FLOW",
        "DEBUG / Vexi 제어칸 기입",
        "UART 로그·확인 포인트",
        "시험 체크리스트",
    ], 1):
        p(f"<li><a href='#c{i}'>{t}</a></li>")
    p("</ol>")

    # ---- 1 목적 ----
    p("<h2 id='c1'>1. 이 채팅의 원래 목적과 달성 여부</h2>")
    p("""<p>이 NEW CHAT에서 줄기였던 목적은 대략 다음이다.</p>
<ul class="loose">
<li>현장마다 박힌 랙/스테이션 <b>하드코딩</b>을, Vexi 티칭·점유 데이터 기반 <code>RackSetting</code>으로 대체</li>
<li>프로토콜·옛 코드는 지우지 않고, 스위치로 신규 경로만 켜기</li>
<li>금지·스테이션 점유 스캔, 정위치(옛 기준), 포크 인가(공통+플래그), DEBUG로 FROM/TO 입력</li>
</ul>""")
    p("""<table>
<tr><th>목적 항목</th><th>상태</th><th>비고</th></tr>
<tr><td>위치번호 데이터화 (Locate)</td><td class="ok"><b>달성</b> (TEST=1)</td><td>Site_N 본문 유지, 포인터만 교체</td></tr>
<tr><td>수동 다음점 Step</td><td><b>달성</b> (TEST=1)</td><td>Ctr_*_RackSetting_REV_PCE</td></tr>
<tr><td>스테이션 FROM/TO 점유→막기</td><td><b>달성</b> (TEST=1)</td><td>FuncCtrl + IsStationCellRow</td></tr>
<tr><td>Init / 플래시 Sdim</td><td><b>달성</b> (TEST=1)</td><td>InitFull</td></tr>
<tr><td>정위치 비트 → Judge 경로</td><td><b>달성</b> (TEST=1)</td><td>ApplyInPositionBits 호출</td></tr>
<tr><td>포크 Enable → 통합 함수</td><td><b>달성</b> (TEST=1)</td><td>CheckForkOutEnable (데이터+센서+플래그)</td></tr>
<tr><td>GT/몰드 Site 복붙 제거</td><td><b>달성(플래그)</b></td><td>deep_dst_relax / forbid_left</td></tr>
<tr><td>옛 Enable 1000줄 센서 완전 복제</td><td><b>부분</b></td><td>핵심 DI·끝단·화물·금지. 엣지 분기는 실기 대조 필요</td></tr>
<tr><td>프로토콜 유지·원본 삭제 안 함</td><td><b>달성</b></td><td>TEST=0 롤백 가능</td></tr>
</table>""")
    p("""<div class="box w">
<strong>한 줄 판정</strong><br>
원래 의도한 “데이터 기반 RackSetting + 스위치로 신규 운용”은 <b>TEST=1 빌드 기준으로 달성된 상태</b>다.<br>
다만 포크 센서층은 옛 Enable 전 분기를 줄 단위로 옮긴 것이 아니라, <b>동일 DI를 쓰는 통합 검사</b>이므로
현장 실기에서 한 번 대조하는 것이 남았다.
</div>""")

    # ---- 2 workflow ----
    p("<h2 id='c2'>2. 전체 워크플로 (0 vs 1)</h2>")
    p(flow("TEST = 0 (기존)", [
        ("start", "부팅 · 플래시 로드"),
        ("", "Site_N 으로 위치번호"),
        ("", "Check_Travel_Hoist_Position_State 비트"),
        ("", "Enable_State / _1 / _2 (Site_No)"),
        ("", "Prohibit = Vexi 금지만"),
        ("ok", "기존과 동일 동작"),
    ]))
    p(flow("TEST = 1 (신규)", [
        ("start", "부팅 · InitFull (정렬·금지·Sdim·Link)"),
        ("", "Locate 로 St/Bay/Lv"),
        ("", "ApplyInPositionBits (Judge→m_St)"),
        ("", "CheckForkOutEnable (CanForkOut+센서+플래그)"),
        ("", "Prohibit + 스테이션 점유칸"),
        ("ok", "수동은 StepBay/StepLevel"),
    ]))
    p("""<pre>Check_Trav_Lift_Postion_State_Proc
  ├─ s_fpPosition
  │    ├─ [0] Site_N → Travel_Hoist_Position_State
  │    └─ [1] RackSetting Locate → ApplyInPositionBits
  └─ s_fpForkEnable
       ├─ [0] Enable_State / _1 / _2
       └─ [1] RackSetting_CheckForkOutEnable
</pre>""")

    # ---- 3 compare ----
    p("<h2 id='c3'>3. 기존 함수 대비 무엇이 바뀌나</h2>")
    p("""<table>
<tr><th>역할</th><th>기존 (TEST=0)</th><th>신규 (TEST=1)</th></tr>
<tr><td>위치번호</td><td>Check_Trav_Lift_Position_No_Site_N</td>
<td>Check_Trav_Lift_Position_No_RackSetting → Locate</td></tr>
<tr><td>정위치 비트</td><td>Check_Travel_Hoist_Position_State</td>
<td>RackSetting_ApplyInPositionBits</td></tr>
<tr><td>포크 인가</td><td>Enable_State / _1 / _2</td>
<td>RackSetting_CheckForkOutEnable</td></tr>
<tr><td>GT deep DST</td><td>함수 _1 선택</td><td>플래그 deep_dst_relax</td></tr>
<tr><td>몰드2 좌금지</td><td>함수 _2 선택</td><td>플래그 forbid_left_at_station</td></tr>
<tr><td>스테이션 점유 막기</td><td>없음(또는 사이트특수)</td>
<td>Sdim FROM/TO + IsStationCellRow</td></tr>
<tr><td>수동</td><td>Site 수동</td><td>Ctr_*_RackSetting_REV_PCE</td></tr>
<tr><td>Site_N / Enable 본문</td><td>사용</td><td>컴파일 유지, 호출 안 함</td></tr>
</table>""")
    p("""<div class="box">
<strong>안 바뀐 것</strong><br>
· Vexi 통신 프로토콜 · 금지랙 Vexi 목록 자체 · DST 등 <b>센서 하드웨어</b><br>
· Project_Site_No 는 DEBUG_CTR_15 등 표시용으로 계속 세팅됨 (포크 함수 선택에는 TEST=1에서 안 씀)
</div>""")
    p("""<h3>점유표 vs 실시간 DI</h3>
<table>
<tr><th></th><th>점유 FROM/TO</th><th>DST/ODST·끝단·화물</th></tr>
<tr><td>성격</td><td>설정(플래시)</td><td>지금 센서 ON/OFF</td></tr>
<tr><td>입력</td><td>DEBUG 4~7번 칸</td><td>DI 포트</td></tr>
<tr><td>역할</td><td>칸 작업 막기</td><td>포크 뻗기 직전 안전</td></tr>
</table>
<p class="small">둘 다 CheckForkOutEnable 안에서 순서대로 본다. 점유표로 센서를 “대체”한 것이 아니다.</p>""")

    # ---- 4 internal flow ----
    p("<h2 id='c4'>4. 정위치·포크 내부 FLOW</h2>")
    p(flow("ApplyInPositionBits", [
        ("start", "PosFork1 St/Bay/Lv"),
        ("dec", "번호 없음?"),
        ("bad", "비트 전부 0"),
        ("ok", "JudgeInPosition (prev 비트로 hys)"),
        ("", "m_St Position1 기록"),
        ("", "Home / Maint / Inv InPosition"),
    ]))
    p(flow("CheckForkOutEnable", [
        ("start", "Setup/Force? → 양측 OK"),
        ("", "정책 플래그 (GT/몰드)"),
        ("", "CanForkOut 좌·우 (정위치·점유·금지)"),
        ("", "SensorForkOk (DST·끝단·화물…)"),
        ("", "Check_Prohibit_Rack 현재칸"),
        ("ok", "ForkOut_Left/Right_OK"),
    ]))

    # ---- 5 DEBUG ----
    p("<h2 id='c5'>5. DEBUG / Vexi 제어칸 기입</h2>")
    p("""<div class="box g">전제: <code>TEST_PCE_RACKSETTING=1</code> 빌드 · Setup 모드 · UART 로그 ON</div>""")
    p("""<table>
<tr><th>칸</th><th>값</th><th>의미</th></tr>
<tr><td><b>4</b></td><td>1001~1050</td><td>스테이션 1~50 점유 편집 시작</td></tr>
<tr><td>4</td><td>0 / 9300 등</td><td>편집 종료 (원래 모드칸으로 복귀)</td></tr>
<tr><td><b>5</b></td><td>0</td><td>축 = 주행(Trav)</td></tr>
<tr><td>5</td><td>1</td><td>축 = 승강(Lift)</td></tr>
<tr><td>5</td><td>2</td><td>이 스테이션 점유 삭제·저장</td></tr>
<tr><td><b>6</b></td><td>1~300000</td><td>FROM (mm)</td></tr>
<tr><td><b>7</b></td><td>1~300000</td><td>TO (mm) → 저장</td></tr>
</table>""")
    p("""<h3>권장 순서 (예: St5)</h3>
<ol class="loose">
<li>4 = <code>1005</code></li>
<li>5 = <code>0</code> → 6 = Trav FROM → 7 = Trav TO</li>
<li>5 = <code>1</code> → 6 = Lift FROM → 7 = Lift TO</li>
<li>4 = <code>0</code> 으로 종료</li>
<li>Trav·Lift <b>둘 다</b> 있어야 점유 유효 (한 축만이면 무시)</li>
<li>start==end 허용 (한 점 = 칸 하나)</li>
</ol>""")
    p(flow("DEBUG 입력", [
        ("start", "4번 = 1000+St"),
        ("", "5번 = 축"),
        ("", "6번 = FROM"),
        ("ok", "7번 = TO → 저장 → BuildRange"),
        ("", "4번 다른값 → 종료"),
    ]))
    p("""<h3>일지 한 줄</h3>
<pre>TEST=1 | St__ | Trav __~__ | Lift __~__ | 기대 Bay__ Lv__ | 로그 OK?</pre>""")

    # ---- 6 logs ----
    p("<h2 id='c6'>6. UART 로그·확인 포인트</h2>")
    p("""<table>
<tr><th>로그</th><th>의미</th></tr>
<tr><td>Station dim edit start/end</td><td>편집 시작·종료</td></tr>
<tr><td>axis=Trav/Lift / range saved</td><td>축·구간 저장</td></tr>
<tr><td>ALARM: …</td><td>잘못된 칸/순서</td></tr>
<tr><td>WARNING: incomplete / touches edge</td><td>한 축만 / 경계 딱 닿음</td></tr>
<tr><td>LINK teach outside / overlaps Prohibit</td><td>티칭∉구간 / 점유∩금지</td></tr>
<tr><td>ForkEnable L= R= …</td><td>포크 인가 결과(불가 시)</td></tr>
</table>
<p>화면: <code>PosFork1.St/Bay/Lv</code>, 정위치 비트, <code>ForkOut_*_OK</code>, DEBUG_CTR_15=Site_No</p>""")

    # ---- 7 checklist ----
    p("<h2 id='c7'>7. 시험 체크리스트</h2>")
    p("""<h3>TEST=0</h3>
<ol class="loose">
<li>기존과 동일 번호·포크·금지인지</li>
<li>[RackSetting] FuncCtrl/Init 로그가 없어야 함</li>
</ol>
<h3>TEST=1</h3>
<ol class="loose">
<li>정위치에서 St/Bay/Lv · 비트</li>
<li>점유 입력 후 해당 랙칸 작업 막힘 (Result 11)</li>
<li>스테이션 자체 작업은 막히지 않는지</li>
<li>포크 Left/Right OK ↔ DST·끝단 실센서</li>
<li>GT/몰드면 플래그 동작 (deep / 좌금지)</li>
<li>이상 시 TEST=0 재빌드 롤백</li>
</ol>""")
    p("""<div class="box g">
<strong>검색 키워드</strong>: <code>TEST_PCE_RACKSETTING</code>, <code>261209_PCE</code>,
<code>ApplyInPositionBits</code>, <code>CheckForkOutEnable</code>
</div>
<p class="meta">끝 — docs/manual/racksetting_guide/RackSetting_PCE운용해설서</p>
</body></html>""")
    return "\n".join(a)


def main() -> None:
    html = build()
    OUT.write_text(html, encoding="utf-8", newline="\n")
    print("Wrote", OUT, "bytes", OUT.stat().st_size)


if __name__ == "__main__":
    main()
