# SRM 펌웨어 학습 로그

> AI·사용자 공통 진도표. Step 완료 시마다 갱신한다.  
> **펌웨어 원본(`Core/**`)은 절대 수정하지 않는다.** 실습은 별도 VS 프로젝트.

**마지막 갱신:** 2026-07-28 (휴업 직전 — L2 Step5 안내까지)

### 저장 경로

| 구분 | 경로 |
|------|------|
| **원본** | 프로젝트 `_study/LEARNING_LOG.md` |
| **사본** | 바탕화면 `srm_study_backup\LEARNING_LOG.md` (갱신 시 덮어쓰기) |
| 규칙 사본 | 같은 폴더에 `learning-progress.md`, `teacher-mode-study.md` |

AI는 로그 수정 후 `srm_study_backup`에 md를 **항상 재복사**한다.

---

## 학습자 프로필

- 설계 경험: 포크/주행/승강 **물리·유기적 연계**는 알고 있음
- 약점: 세부 상태머신, 동작조건, 변수, 중구난방 코드 가독성
- 언어: 한국어 / 선생님모드(스텝·적층·쉬운 말)
- 도구: Cursor + 별도 Visual Studio C 연습 프로젝트 (`ModbusStudy` 등)
- 학습 감각: **줄기(입구 함수·Sub_Run_Step) 역추적**이 통독보다 잘 맞음

---

## 실습 파일·코드 안내 규칙 (합의) — 영구

1. **새 레이어 = 새 파일** (이전 파일에 이어 붙이지 않음)
2. **이전 레이어 파일은 전부 빌드 제외** (삭제는 하지 않음)
3. 파일/함수 이름: **`Lecture` 금지** → 레이어명 사용  
   - `L0_mainloop.cpp` / `L0_Run`  
   - `L1_comm_real.cpp` / `L1_Run`  
   - `L_MAP_phonebook.cpp` / `L_MAP_Run`  
   - `L2_fork_scenarioA.cpp` / `L2_Run`
4. **`main` 충돌 방지**: 진입은 `L*_Run`. `main`은 현재 파일에만
5. AI 코드 안내: **그 Step까지 완성본 전체** (이전 Step 내용 축소·삭제 금지)
6. `unsigned long` printf는 `%lu` (MSVC)
7. **【영구·최우선】 사용자 코드 베이스 적층**  
   - 사용자가 붙여 준(또는 직전 Step) 코드를 **뼈대로 고정**한다.  
   - 선생님 취향으로 **구조·스타일·변수명·순서 갈아엎기 금지**.  
   - 새 Step은 **기존 위에 덮어쓰는 수정이 아니라, 아래(또는 새 함수·새 구간)에 쌓아 나간다**.  
   - 허용: 컴파일 깨짐·치명적 오타(`#include`, `%lu`, `\n`)만 **최소 수술**.  
   - 가독성 개선도 **요청 시에만**, 그것도 기존 로직/구간 유지 + printf 정리 수준.

---

## 커리큘럼 뼈대 (합의된 순서)

```text
① / L1문법     통신 편지 문법     ✅ 완료
L0             메인루프·timer1ms  ✅ 완료
L1             통신 실전 얇게     ✅ 완료 (구 ②)
L_MAP          지도(전화번호부)   ✅ 완료 (구 ③)
L2             축 뼈대(포크A)     🔶 Step1~4 완료 · Step5 안내됨(확인 대기)
L3             모드               ❌ 자동/수동/반자동
L4             작업 연계          ❌ 입출고 1사이클
L5             알람·예외          ❌ 카드로만
L6             터치(HMI)          ❌
L7             디스플레이         ❌
L8             렉/티칭 저장       ❌
L9             기타               ❌ 필요 시
```

원칙: **혈관(통신) → 지도 → 근육(축) → 뇌(모드·작업) → 창구·기억(UI·저장)**

---

## ① Modbus TCP 문법 — 완료

| Step | 내용 | 상태 |
|------|------|------|
| 1~12 | hello~FC23/rx/Sleep(10) | ✅ |

연습 파일: `ModbusTCP_con_study1.cpp` (보관·빌드제외)

---

## L0 메인루프·타이머 — 완료

| Step | 내용 | 상태 |
|------|------|------|
| 1~4 | while / timer1ms / 경과≥10 / 10ms Modbus 자리 | ✅ |

연습 파일: `L0_mainloop.cpp` — `L0_Run`

---

## L1 통신 실전 얇게 — 완료 (구 ②)

| Step | 내용 | 상태 |
|------|------|------|
| 1 | Manager / WriteRead_1 / Rx 이름 연결 | ✅ |
| 2 | 가짜 맵 → words[] (int32 pos→uint32 쪼개기) | ✅ |
| 3 | Manager 10ms 모형 | ✅ |
| 4 | 맵→swap→FC23→Rx 한 흐름 정리 | ✅ |

연습 파일: `L1_comm_real.cpp` — `L1_Run`  
**익힌 것:** read_ref=시작 칸(국번 아님), UnitID/소켓과 구분, 음수 pos 비트 쪼개기 이유  
**안 익힌 것:** 실 TCP, 엑셀 실맵, Vendor 상세

---

## L_MAP 지도(전화번호부) — 완료 (구 ③)

| Step | 내용 | 상태 |
|------|------|------|
| 1 | COMM 줄기 (SRM_Manager→Modbus…) | ✅ |
| 2 | AXIS 줄기 (Trav/Lift/Fork Sub_Run_Step) | ✅ |
| 3 | 읽기 규칙 A/B/C (통신 vs 포크 vs 타축) | ✅ |

연습 파일: `L_MAP_phonebook.cpp` — `L_MAP_Run`

**핵심 이해 (합의):**
- `Fork_Auto_Position_Control` = 감독(시나리오·스텝·조건)
- `Auto_Position_Control_Fork` = 배우(위치·VelType → 인버터 명령 작성)
- 축 추적: `m_*_Sub_Run_Step` 검색 → switch 따라가기 (통독 금지)

---

## L2 포크 시나리오A — 진행 중

연습 파일: `L2_fork_scenarioA.cpp` — `L2_Run`  
(이전 레이어 파일 전부 빌드 제외)

| Step | 내용 | 상태 |
|------|------|------|
| 1 | 장면 번호 (STAND_BY~ERROR_STOP) | ✅ |
| 2~3 | 감독 switch + MOVE_1에서만 배우 호출 | ✅ |
| 4 | COMPLETE(50) / ERROR_STOP(100) → STAND_BY 회귀 (`run_one_cycle`) | ✅ |
| 5 | 실기 대조(검색·읽기만) — 맵 표 printf 안내됨 | 🔶 다음 세션에서 검색 확인 후 완료 |

**익힌 뼈대:**
- 호출 1번 = 장면 1칸 (FSM)
- 감독 vs 배우 분리, MOVE_1에서만 actor
- 정상 `…→13→50→0` / 실패 `MOVE_1→100→0`
- 실기 앵커: `Fork_Auto_Position_Control` ~41569, `Auto_Position_Control_Fork` ~3629, `enumAUTO_POS_CTR_FORK_SEQ` ~h:2281, MOVE_1 actor ~41885
- 실기 enum은 MOVE_2 뒤 장면이 더 많음 → L2는 줄기만

**합의 (2026-07-28):** 앞으로 강의 코드는 **사용자 기존 코드를 수정·갈아엎지 말고 아래에 쌓기**를 영구 규칙으로 적용.

---

## 다음 할 일

1. **L2 Step 5 확인** — Cursor에서 위 심볼 검색·열어보기 → `L2 Step 5 완료` 신호  
2. L2 완료 후: Travel/Lift **같은 감독·배우·step 패턴** 맛보기, 또는 **L3 모드**
3. 이전 레이어 파일 빌드 제외 유지

---

## 완료 시 갱신 규칙 (AI)

1. 표·체크·「다음 할 일」수정  
2. `learning-progress.mdc` 한 줄 요약 동기화  
3. 바탕화면 `srm_study_backup\` md 덮어쓰기  
4. **Core/** 수정 금지

---

## 메모 / 사용자 합의

- 선생님모드: `.cursor\rules\teacher-mode-study.mdc`
- **원본 펌웨어 절대 변경 금지** (스터디 한정; RackSetting 프로토타입 작업은 별도)
- 이름: Lecture 말고 **L0 / L1 / L_MAP / L2…**
- 줄기 역추적이 학습에 잘 맞음
- **코드 적층: 사용자 베이스 고정 · 아래에 쌓기 · 선생님식 전면 재작성 금지 (영구)**

### 펌웨어 DEBUG 플래그 알림 (2026-12-10 / rev261210)

사용자: 「debug 전용 테스트 플래그 켜 놨는데 나중에 까먹으면 알려줘」

- `TEST_PCE_RACKSETTING = 1`
- `TEST_PCE_STATION_SDIM_FORCE = 1` ← 현장 나가기 전 **0** 으로
- 에이전트 스토어: `DEBUG_FLAGS_ON_rev261210.md`
