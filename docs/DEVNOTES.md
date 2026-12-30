# 개인용 FTP 서버 (Win32 C, VS2015) 개발 노트

> 개발 과정에서 정리한 설계·결정 기록입니다. 사용법은 [MANUAL.txt](MANUAL.txt) 를 보세요.

## 요구사항
- Windows 10 PC에서 혼자 쓸 FTP 서버, 루트 D:\ftp
- VS2015, C, UI는 순수 Win32 API(MFC 없음)
- 기능·UI는 Serv-U 6.4 참고 (기존 Serv-U 6.x 를 대체하는 개인용, VPN 경유 접속을 전제)
- 배포용 임시 실행 위치: bin\x64\Release\FtpServer.exe (+ FtpServer.ini)

## v1.0 구조
- src/common.h 설정 구조체(CONFIG/USERACCT/DIRACCESS/IPRULE), 권한 비트 P_FREAD..P_INHERIT
- src/util.c 로그(화면+Logs\FtpServer_YYYYMMDD.log UTF-8), IP 규칙 매칭, 경로 유틸
- src/config.c FtpServer.ini(UTF-16LE, 임시파일→교체), SHA-256+salt(CryptoAPI), HKCU Run
- src/server.c 리스너(SO_EXCLUSIVEADDRUSE), 세션 목록, 통계, 로그인 실패 차단(기본 5회/10분)
- src/session.c 세션당 스레드, 홈 잠금(GetFullPathName 재검사), 최장일치 디렉터리 규칙, PASV/EPSV/PORT/EPRT, LIST/NLST/MLSD/MLST, RETR/STOR/APPE/REST, ABOR, 속도 제한, UTF-8(깨지면 CP949 재시도)
- src/main.c 트리+분할선+페이지, 트레이(실행/정지 아이콘), 중복실행 방지, DPI aware
- src/pages.c 로컬서버/설정/사용자목록/사용자(계정·디렉터리 접근·IP 접근·제한 탭)/세션/로그
- 인코딩: .c/.h UTF-8 BOM+CRLF, .rc UTF-16LE (한글 리소스 깨짐 방지). RC 문자열 안의 \ 는 \\ 로
- CRT 정적 링크(/MT, /MTd) → VS 런타임 DLL 불필요(확인: 시스템 DLL만 import). Win32(x86) 구성도 있음 → x86 exe 하나로 32/64비트 Windows 모두 실행

## v1.1 FTPS (Schannel) — 사용자 PC에서 동작 확인
- src/tls.c/.h: SSPI Schannel 서버, 명시적 FTPS만(AUTH TLS/SSL, PBSZ 0, PROT P/C, CCC 거부), TLS 1.2 + SCH_USE_STRONG_CRYPTO
- 인증서: CurrentUser\MY, INI TlsCert = SHA-1 지문. 없으면 자체 서명 자동 생성(CN=PersonalFtpServer, RSA2048, SHA-256). 유효기간 TlsYears(1~99, 기본 10)
- 암호화 필수 옵션: 평문 USER 530, PROT P 없는 데이터 명령 521
- FileZilla 확인: TLS1.2 AES-256-GCM, 목록/다운로드/한글 파일 업로드 OK
- 스크롤 화면 깨짐 수정: 스크롤 페이지에서 WS_CLIPCHILDREN 제거 + DeferWindowPos

## v1.2 — 2026-12-10
### 그룹 + 홈 자동 생성 (사용자 PC 빌드·동작 확인)
- 트리 "그룹" 노드. 그룹은 USERACCT 재사용, INI [Groups]/[Group%d]. 인덱스 = idx | GROUP_FLAG(0x4000)
- 사용자 Group= 소속 1개. 로그인 시 합치기: 디렉터리 규칙 = 사용자+그룹(같은 경로 사용자 우선), IP 규칙 사용자→그룹, 제한 0이면 그룹 값, 사용자 홈 비면 그룹 홈
- %USER% → 로그인 이름 치환(홈, 규칙 경로). 홈 없으면 첫 로그인 때 생성, %USER% 든 규칙 폴더도 홈 안이면 생성
- 새 사용자 창에서 그룹 기본 홈 그대로면 홈을 비워 저장(그룹 홈 따라감)
- 사용자 디렉터리 탭에 그룹 규칙도 "[그룹 X] 경로"로 보기 전용 표시, 홈 밖 규칙은 "(홈 밖 - 안 보임)" 표시
- 목록(LIST/NLST/MLSD)에서 적용 규칙이 하나도 없는 항목은 숨김 → 다른 사용자 폴더 안 보임. 단, 상위 규칙에 상속(I)이 켜져 있으면 보임 (사용자가 D:\ftp 목록만+상속 상태로 dev 폴더가 보였던 사례)
### 로그
- 로그 파일 기록 기본 끔. LogMaxMB(기본 10, 하루 한도 넘으면 그날 중단), LogKeepDays(기본 30, 지난 파일 삭제) — INI 전용
### 로그인 메시지 파일 (Serv-U Signon message)
- 설정 SignonFile, 로그인 성공 시 230- 여러 줄. 변수 %Name %IP %Date %Time %U24h %UAll %UNow %ServerDays/Hours/Mins/Secs %ServerKbDown/KbUp %ServerFilesDown/FilesUp %ServerAvg %ServerKBps
- 파일 인코딩 자동(UTF-8/UTF-16/CP949), 64KB 이하, 설정 화면 [미리보기]
- 통계는 프로그램 실행 이후 값(재시작 시 0). 받은·보낸 파일 수 새로 집계
### 처음 설정 (setup.c)
- INI 없이 처음 실행하면 "처음 설정 - 예제 구성 만들기" 창, [서버] 메뉴 → [예제 구성 만들기]로 다시 열기
- 기본 루트 <실행 폴더>\FtpServer, 폴더: admin(관리자 전용), public(모두 읽기·올리기, 삭제는 관리자), docs/videos/music(모두 읽기), home\<이름>(본인 전체, 첫 접속 때 생성) — 사용자가 처음 제시한 admin_home/common_share/document/movie/user_home 이름을 사용자 요청으로 바꿈
- 그룹 ADMIN: 홈=루트, 루트 전체 권한 / 그룹 USER: 홈=루트, 루트 목록만(상속 없음)+위 규칙
- 관리자(필수)·일반 사용자(선택) 이름·비밀번호 입력(비밀번호 필수), Greeting.txt 예제(실행 폴더) 생성 선택
- 설정 rootDir = 루트\home
### UI 축소 (사용자 요청 "너무 크다, 세련되게")
- 대화상자 글꼴 9pt, 트리 10pt(테두리·선 없음, 행 전체 선택), 제목 12pt 세미볼드, 페이지 흰 배경 + 제목 아래 구분선

## v1.3 — 2026-12-10 (사용자 PC 빌드 확인)
### 장기 구동 안정성 점검
- 가동 시간 GetTickCount → GetTickCount64 (49.7일 넘김 문제), 64비트 통계 읽기 Interlocked(x86 빌드), 제어 소켓 SO_KEEPALIVE
- 점검 결과 이상 없음: 세션 종료 시 소켓·TLS·스레드 핸들·메모리 해제, 파일 핸들 닫힘, 차단 표 64칸·로그인 기록 4096칸·화면 로그 40만 자 상한, 유휴 10분, 데이터 소켓 타임아웃
- 동시 접속 추정: 세션당 약 100KB + 스레드(1MB 예약), 실사용 100명 안팎 무난. 실제 한계는 PASV 포트 범위(기본 101개)·최대 세션 수(기본 20)·회선. x86은 ~1500 스레드가 이론 한계
- health check(자체 접속 시험·자원 감시·디스크/인증서 점검) 설계 제안만 함 — 사용자 답 대기
### Windows 서비스 모드 (service.c) — 재부팅 시 로그인 없이 자동 실행
- [서버] 메뉴 → [Windows 서비스...]: 등록/해제/갱신 (UAC로 자기 자신을 /svc-install, /svc-remove, /svc-cert 실행)
- 서비스 PersonalFtpServer, 자동 시작, LocalSystem, "exe /service". 실패 시 5/10/30초 후 재시작. SDDL로 대화형 사용자(IU)도 시작·정지 가능
- 관리 창 시작 시 서비스를 멈추고 서버 넘겨받음(autoStart 꺼져 있어도 넘겨받았으면 시작). 종료·로그오프 시 서버가 돌고 있었으면 서비스 재시작
- 서비스는 INI 읽기 전용(Config_Save 무시), 로그 파일 항상 기록, 시작 실패 시 10초(처음 1분)/1분 간격 재시도
- FTPS 인증서: 등록 시 CurrentUser\MY → LocalMachine\MY 로 PFX 내보내기/가져오기(키 내보내기 가능해야 함). 설정에서 인증서 바꾸면 서비스용 복사 여부 질문
- 주의: 등록된 exe 경로 고정(빌드 폴더 등록 시 서비스 실행 중 재빌드 불가 → 고정 폴더 복사 권장), 네트워크 드라이브는 서비스에서 안 보임
### 가상 경로 (Serv-U Virtual Path) — 사용자가 다른 디스크(H:\, I:\, D:\)를 홈 아래 (1)(2)(3)으로 연결하려다 홈 밖 경고로 막혀 요청
- 서버 전체 설정, INI [VirtualPaths] Count, Phys%d, Map%d, Name%d (최대 16). 설정 페이지 하단 목록 + 추가/편집/삭제(IDD_VPATH: 보일 이름 / 실제 경로+찾아보기 / 연결 위치+찾아보기), 변경 즉시 저장(적용 버튼 아님), 다음 로그인부터
- Map 에 %HOME%(사용자 홈)·%USER% 사용. 보이는 위치 = Map\Name, 사용자 홈 안(홈 자체 제외)일 때만 그 사용자에게 적용
- session.c: 로그인 시 BuildVPaths → vpLog/vpPhys. VToRealL 이 홈 기준 논리 경로 계산 후 최장 일치 연결로 실제 경로 변환. 목록에 가상 폴더 추가(같은 이름 실제 폴더보다 우선, 대상 없으면 숨김)
- 권한: 실제 경로에 규칙이 있으면 그 규칙, 없으면 보이는 위치 경로의 규칙(GetPermRaw matched 여부로 판단)
- 가상 폴더 자체는 RMD/RNFR/DELE 거부. RNTO 파일은 MOVEFILE_COPY_ALLOWED(다른 디스크 이동)
- 디렉터리 탭: 가상 경로 대상 안의 규칙은 "홈 밖" 경고·표시 안 함
- 처음 설정 창에도 추가(사용자 요청): 고정 디스크 자동 나열(체크 상자, 기본 해제, 이름 "X드라이브"), [폴더 추가...], [편집...](더블클릭), 일반 사용자 권한 콤보(안 보임/읽기 전용/읽기·올리기). Map = 루트 경로 직접, USER 권한은 실제 경로 규칙으로 추가. 예제 폴더 이름과 겹치는 이름 금지

## 2026-12-11 추가 수정
- 디렉터리 접근 탭에 가상 경로 안내 줄 "[가상] 연결위치\이름 → 실제경로 (적용 상태)" 표시(그룹·사용자 모두). 선택 시 [경로 변경]/더블클릭 = 가상 경로 편집, [삭제] = 가상 경로 삭제, 권한 체크·전체 권한·읽기 전용 = 실제 경로 규칙 생성/수정. 폴더 없으면 "폴더 없음" (사용자 확인: 표시됨)
- 처음 설정에서 USER "안 보임" 선택 시 USER 규칙이 없는 것이 정상 (사용자가 안 보인다고 문의했던 원인)
- 가상 경로 편집 창: 실제 폴더 없으면 만들기 제안. 처음 설정도 체크한 가상 경로 폴더 자동 생성
- 설정 페이지·처음 설정 창의 가상 경로 GROUPBOX → LTEXT 제목("■ 가상 경로 ...")으로 교체. 그룹 상자가 WM_CTLCOLOR 흰 브러시로 안쪽 목록을 덮어 내용이 사라지던 문제. (중간에 넣었던 FixGroupBoxes = 모든 그룹 상자 HWND_BOTTOM+CLIPSIBLINGS 는 페이지 전환 시 화면 깨짐을 일으켜 전부 제거, 함수만 util.c 에 남음)
- 스크롤 페이지 머리(제목·적용·되돌리기) 고정, 머리 영역으로 올라간 컨트롤은 숨김(FtpScrHide 속성)
- 사용자/그룹 페이지 창 크기 따라 늘어남: 탭·목록이 채우고 오른쪽·아래 컨트롤은 붙어서 이동, 디렉터리 목록 0열/IP 목록 1열이 폭 채움 (UserPage_Layout)
- 로그인 메시지 파일 상대 경로 지원: 실행 폴더 기준(ExeRelToFull/FullToExeRel), 저장 형식 ".\Greeting.txt"
- 처음 실행(INI 없음) 시 실행 폴더에 Greeting.txt 없으면 예제로 자동 생성(Setup_EnsureGreeting, 기존 파일은 안 건드림). 처음 설정 건너뛰기 시 SignonFile 비어 있으면 ".\Greeting.txt" 지정
- 220 인사·230 로그인 메시지는 OPTS UTF8 합의 전이면 CP_ACP(CP949)로 전송 → FileZilla 한글 깨짐 해결 (사용자 확인 완료)
### 보안 점검 (사용자 요청: strcpy 등 위험 함수 점검)
- wcscpy/wcscat 전부 WCpy/WCat(항상 NUL 종료, 잘리면 FALSE)로 교체. 배열용 매크로 WCPY/WCAT. wcscpy_s 는 넘치면 프로세스 종료라 미사용
- ArgToWide 가 너무 긴 인자면 501 + 보안 로그 (빈 인자로 현재 폴더에 RMD 등이 적용되는 것 방지)
- server.c ipText(32)←bindIp(64) 넘침 가능성 수정, tls.c 수신 버퍼 크기 검사(cbMaximumMessage+16 초과 시 실패)
- 무차별 대입 방어(기존): 실패 시 1초 지연, 접속당 3회 실패 끊음, 같은 IP 10분 내 5회 실패 → 10분 차단(INI HammerFails/HammerBanMin, [설정] 보안 칸). 127.0.0.1 은 차단 제외, 차단 목록은 메모리(재시작 시 해제)
- CAPTCHA 는 FTP 프로토콜상 불가(USER/PASS 텍스트뿐)라고 안내
### 허용 TLS 버전 선택 (미래 대비, Windows 11 이전 대비)
- [설정] FTPS 칸 "허용 TLS 버전" 콤보, INI TlsVersion: 0 = TLS 1.2 이상(1.2+1.3, 기본·권장), 1 = 1.3만, 2 = 1.2만. SSL3/TLS1.0/1.1 은 원래부터 거부
- 서버 TLS 1.3 은 Windows 11(22000)/Server 2022(20348) 이상만 → RtlGetVersion 빌드 검사(Tls_Os13). 미지원 OS 에선 1.2 로 동작, "1.3만"이면 로그 경고. 콤보 문구에도 "이 PC는 1.2만" 표시
- 1.3 사용 시 SCH_CREDENTIALS(직접 정의 FTP_SCH_CREDENTIALS, grbitDisabledProtocols = ~허용), 실패하면 기존 SCHANNEL_CRED TLS 1.2 로 대체. 1.2 전용은 기존 방식 그대로
- TLS 1.3 핸드셰이크 뒤 메시지: DecryptMessage SEC_I_RENEGOTIATE → 남은 데이터를 AcceptSecurityContext 로 처리(PostHandshake). TLS 1.2 재협상은 계속 거부
- 버전 바꾸고 적용하면 자격 증명 다시 생성(새 접속부터). 서버 시작 시 로그 "TLS: 허용 버전 ..."
- TLS 1.3 실제 접속은 Windows 11 PC 에서만 시험 가능 — 미검증 (특히 FileZilla 데이터 연결 세션 재사용)

### v1.4 — 2026-12-12 (서비스 UI 이동, 업데이트 bat, 트레이·스크롤 수정)
- [설정] 옵션 칸에 "Windows 서비스로 등록 (로그인 없이 실행)" 체크 + 상태 글(IDC_SET_SVC/SVCINFO). 실제 등록 상태 기준, [적용] 때 달라졌으면 UAC로 등록/해제(Svc_Apply). 등록된 경로가 지금 exe 와 다르면 상태 글에 표시, 체크 상태에서 [적용]하면 경로 갱신. [서버] 메뉴의 "Windows 서비스..." 항목과 Svc_ConfigDialog 삭제
- 로컬 서버 화면에 "Windows 서비스" 줄(5초 캐시). Svc_Describe: 미등록 / 서비스가 서버 동작 중 / 이 관리 창이 서버 담당
- dist\update.bat, rollback.bat (CP949, 고정 폴더 exe 옆에 복사): new\FtpServer.exe 두고 실행 → 관리자 확인 → 서비스 정지 → 그 폴더 exe 로 실행 중인 관리 창 강제 종료(핸드백 방지) → FtpServer.exe.bak 백업 → 교체(잠금 15초 재시도, 실패 시 이전 파일로 재시작) → 서비스 시작, 관리 창은 탐색기로(일반 권한) 다시 실행. ini/Greeting/Logs 안 건드림. 버전(FileVersion) 표시
- 트레이 아이콘 소실 대책: NIM_MODIFY 실패 시 NIM_ADD 재등록(1초 타이머 + 로그 "트레이 아이콘이 사라져 다시 등록했습니다"), TaskbarCreated 를 ChangeWindowMessageFilterEx 로 허용(관리자 권한 실행 대비)
- 스크롤 깨짐 원인: Scroll_To 가 WM_SETREDRAW(FALSE) 상태에서 숨김 검사 → 부모 WS_VISIBLE 이 꺼져 IsWindowVisible 이 항상 FALSE → 머리 밑으로 올라간 컨트롤이 안 숨겨짐. 자기 스타일(WS_VISIBLE)로 판단하고 SETREDRAW(TRUE) 뒤에 실행하도록 수정
- 설정 페이지 높이 578 DLU(기본값 이하 +30 이동). 버전 1.4
- 알려진 위험(미해결, 제안): 관리 창이 서비스를 멈추고 서버를 넘겨받는 구조라, 창이 강제 종료·비정상 종료되면 다음 부팅까지 아무도 서버를 안 돌림. 대안: 서비스를 멈추지 않고 사용자 정의 제어 코드로 서버만 일시 정지 + 관리 창이 쥔 뮤텍스가 풀리면 서비스가 자동 재개

### TLS 필수 기본값 — 되돌림
- 한때 TlsRequire 기본 1 + 처음 설정에서 강제로 켬 → 사용자가 VPN 경유 접속이라 불필요, 탐색기 ftp:// 안 되는 문제로 되돌림
- 현재: TlsEnable 켬, TlsRequire 기본 0(평문도 허용). [설정] "암호화 연결만 허용" 체크박스로 선택 가능, 끌 때 확인 창
- 사용자 INI 도 TlsRequire=0
- 주의: 파일 내보낼 때 BOM 중복(EF BB BF 두 번)으로 빌드 오류 낸 적 있음 → 내보내기 시 기존 BOM 제거 후 utf-8-sig

## 결정 사항
- 사용자는 항상 홈 디렉터리 잠금 (Serv-U의 lock in home 해제 옵션 없음) — 홈 밖 폴더는 가상 경로로 연결
- 덮어쓰기 = 쓰기+삭제 권한, 이어올리기 = 추가 권한 (Serv-U 방식)
- PASV 외부 주소는 공인 IP 클라이언트에만 사용, 사설 IP(LAN/VPN)는 로컬 IP 응답
- 비밀번호 비우면 아무 비밀번호 허용(익명용) — 적용 시 경고
- 사용자 설정 변경은 다음 로그인부터 적용
- 서비스 모드: v1.4 까지는 관리 창이 서버를 넘겨받는 방식, v1.5 부터 서비스(엔진)/관리 창 완전 분리(IPC)로 변경 (사용자 선택)
- 서비스 저권한 가상 계정(NT SERVICE\...) 실행: 사용자가 불편하다고 적용 안 하기로 함 (LocalSystem 유지)
- 외부 접속은 VPN 경유 → TLS 필수·사설 IP 평문 허용 옵션 불필요

## 미구현 / 다음 후보
- 암묵적 FTPS(990), TLS 1.3, IPv6, 할당량, 통계 INI 저장, health check
- 차단 시간 단계적 증가, 차단 목록 보기/해제 (제안만)
- 가상 경로 변경을 [적용] 방식으로 바꿀지 — 사용자 답 없음
- 빌드 검증은 사용자 PC(VS2015)에서 — 작성 환경에 Windows SDK 없어 컴파일 미확인. 2026-12-11 변경(안전 문자열, 크기 조절, LTEXT, TLS 기본값, Greeting 자동 생성)까지 사용자 PC 빌드·실행 확인

## v1.5 구조 변경 - 서비스/관리 창 완전 분리 (Serv-U 방식)
- 서비스가 항상 서버(엔진)를 실행. 관리 창은 서버를 넘겨받지 않고 파이프 `\\.\pipe\PersonalFtpServerCtl`(src\ipc.c)로 연결해 상태·세션·로그 조회와 시작/정지/설정 다시 읽기를 요청.
- 창을 열고 닫거나 강제 종료해도 서버는 계속 실행. 서비스로 등록 안 했으면 예전처럼 창이 직접 서버 실행.
- 프로토콜: IPCREQ/IPCRESP(magic 0x53505446, proto 1), 명령 HELLO/STATUS/SESSIONS/KICK/START/STOP/RELOAD/LOG. 서비스는 로그 600줄 순환 버퍼 보관, 창이 1초마다 폴링.
- 설정 저장(Config_Save) 직후 g_remote 이면 Eng_Reload → 서비스가 INI 재로드(TLS 변경 시 자격 증명 재생성). 포트/바인드 변경만 서버 재시작 필요.
- 서비스 연결 끊기면 상태바에 "서비스 연결 안 됨", 자동 재연결. 창-서비스 버전 불일치 시 로그 경고.
- 로그 파일은 서비스만 기록(g_logNoFile). Svc_TakeOver/HandBack 삭제.
- 빌드 필요(ipc.c 추가). 미검증: 서비스 첫 연결, 정지/시작 버튼, 적용 시 재로드, 서비스 등록/해제 전환.

## v1.5 추가 - 설정 백업/복원 (2026-12-12)
- [서버] 메뉴 → "설정 백업..." (FtpServer.ini 를 선택한 파일로 복사, 기본 이름 FtpServer_backup_날짜_시각.ini), "설정 복원..." (IDM_BACKUP/IDM_RESTORE, main.c)
- 복원 순서: 적용 안 한 변경 확인 → 파일 검사([Server] Port 있는지) → 확인 창 → 현재 INI 를 FtpServer.ini.before_restore_날짜 로 보관 → Eng_Stop → INI 교체(.tmp 후 MoveFileEx) → Config_Load + 실행 시 로그온 반영 + (서비스 연결이면 Eng_Reload(TRUE), 아니면 Tls_InitServer) → 사용자/그룹 트리 다시 만들기 → 정지 전에 실행 중이었으면 Eng_Start
- 서버 정지 상태에서 복원하면 서버는 시작하지 않음. 비밀번호 해시가 들어 있어 백업 파일 보관 주의. Greeting.txt·인증서·실제 폴더는 포함 안 됨
- 대화상자 취소·교체 실패 시 이전 설정으로 서버 복귀
- 해결 사례: 그룹 USER 에 D:\ftp\home 목록 규칙이 없으면 home 이 숨겨져 home\dev 가 안 보임(규칙 추가로 해결). 상위 폴더 자동 표시/저장 시 경고는 제안만(미구현)
- 상위 폴더 목록 규칙 자동 추가 (pages.c Acct_EnsureParentRules): 사용자/그룹 [적용] 저장 시, 홈 아래 깊은 폴더 규칙(예 home\%USER%)의 상위 폴더(홈까지)에 규칙이 없고 상속 규칙도 덮지 않으면 "목록 전용·상속 없음" 규칙을 자동 추가(로그 남김). 이미 있는 규칙은 안 건드림, 홈 밖 규칙(가상 경로 대상 등)은 대상 아님. 사용자는 소속 그룹 규칙도 참고. setup.c 마법사는 이미 USER 그룹에 <root>\home 목록 전용 규칙을 만들고 있었음(확인만, 변경 없음)

## v1.5 추가 - 국가별 접속 차단 (GeoIP, 2026-12-14)
- 사용자 결정: 허용 국가·차단 국가 방식 둘 다, 국가 목록 자동 갱신을 처음부터 포함. (판정: 차단 목록에 있으면 거부 → 허용 목록이 있고 거기 없으면 거부. 내부망/VPN 대역·국가 모름·목록 없음은 허용(fail-open))
- 신규 `geocore.c/.h`(Windows 무관): 자체 inflate(gzip), DB-IP Lite CSV 파서(IPv4만, ZZ 제외), 이진 탐색. 리눅스 gcc 로 시험 — 합성 CSV 118만 바이트(30786 구간)를 gzip -9/-1 로 압축해 해제 결과가 원본과 바이트 단위로 동일, 조회 동작 확인. Windows 쪽은 미컴파일.
- 신규 `geo.c`: `geoip.csv.gz`(실행 폴더) 적재, WinHTTP 로 https://download.db-ip.com/free/dbip-country-lite-YYYY-MM.csv.gz (이번 달→1·2개월 전), 300MB·5분 상한, `geoip.new.csv.gz` 로 받아 파싱 성공(1000구간 초과) 확인 후 교체. 갱신 스레드: 시작 30초 뒤 + 6시간마다 확인(파일 없거나 30일 초과), 차단을 켰는데 목록이 없으면 10분 간격 재시도. `Geo_Start/Stop` 은 `Server_Start/Stop` 에 연결(엔진 프로세스에서만 동작 - 서비스 또는 단독 창). `Geo_UpdateNow`(서버가 안 돌면 1회용 스레드).
- 적용 위치: server.c AcceptThread, 접속 직후 Hammer 검사 앞. 거부는 바로 소켓 닫기, 로그 "국가 차단 (CC): IP" 는 같은 IP 10분에 1회(64칸 표).
- CONFIG: geoEnable, geoAuto(기본 TRUE), geoAllow[128], geoDeny[128] / INI [Server] GeoEnable, GeoAuto, GeoAllow, GeoDeny.
- 화면: [설정] 맨 아래 그룹(IDC_SET_GEO 1192 ~ IDC_SET_GEO_INFO 1197), 대화상자 높이 578→710. 저장 시 두 글자 코드만 허용·대문자 정리, 둘 다 비면 안내. [지금 갱신]은 IPC `IC_GEOST`(arg bit0=갱신)로 서비스에 전달, 상태 글은 2초 간격 새로고침.
- 미검증: Windows 컴파일, 실제 db-ip.com 다운로드(서비스 계정 LocalSystem 의 외부 접속), 실제 국가 목록 용량·로딩 시간. 라이선스 표기: README 에 DB-IP CC BY 4.0.

## v1.5 추가 - [서버] 메뉴 "프로그램 업데이트 / 이전 버전으로 되돌리기" (2026-12-14)
- main.c Main_Update/Main_Rollback (IDM_UPDATE 40018, IDM_ROLLBACK 40019). 실행 폴더의 update.bat 을 `ShellExecute runas cmd /c "update.bat /update|/rollback"` 로 호출(UAC 한 번). 자동 재시작은 기존 update.bat 이 담당: 서비스 정지 → 창 종료 → 교체 → 서비스 시작 → 관리 창 재실행(창이 떠 있던 경우).
- 새 파일: 매번 파일 선택 창을 띄움(new\FtpServer.exe 가 있으면 기본 선택, 다른 파일이면 new\ 로 복사). 확인 창에 현재/새 버전(FileVersion) 표시, PE Machine 비교로 32/64비트 다르면 경고(기본 버튼 아니오). update.bat 이 없으면 안내.
- 되돌리기는 FtpServer.exe.bak 이 있을 때만, 버전 표시 후 확인.
- 창에서 직접 종료하지 않음: update.bat 이 창을 종료해야 \"창이 떠 있었음\"으로 판단해 다시 띄움. 미검증: Windows 빌드, UAC 경로, 재시작 흐름.

## v1.5 추가 - 국가 선택 창 + 접속 기록(국가별) (2026-12-14)
- 신규 `geoui.c`: 국가 한국어 이름 표 250개(ISO 3166 코드 기준, 소스 내장, `Geo_CountryName`).
  - 국가 선택 창(IDD_GEOPICK 215): 체크 목록(가나다순) + 찾기(이름 일부 또는 코드) + [모두 해제] + 선택 개수. 확인하면 "KR,JP" 형태로 [설정] 칸에 채움(표에 없는 코드는 그대로 보존, 최대 40개국). [설정] 차단/허용 칸 옆 [선택...] 버튼(IDC_SET_GEO_DENYPICK/ALLOWPICK).
  - 접속 기록 창(IDD_GEOREC 216, [설정] "접속 기록 보기..." 버튼): 최근 시각 / IP / 국가(코드+이름) / 결과(차단·허용) / 횟수. 3초 자동 새로 고침, 목록 비우기, 선택한 줄의 나라를 차단/허용 칸에 추가(`SettingsPage_AddCountry` → 저장은 [적용]).
- geo.c: `Geo_IsBlocked` 가 내부망·VPN 이 아닌 모든 접속을 IP·결과별로 기록(최대 200줄, 가득 차면 가장 오래된 줄 교체, 서버 재시작 시 비워짐). 차단 기능이 꺼져 있어도 목록 파일이 있으면 국가를 기록. `Geo_Snapshot`/`Geo_ClearRecords`.
- IPC `IC_GEOREC`(arg bit0 = 비우기)로 서비스 연결 중에도 조회: `Eng_GeoRecords`. GEOREC 28바이트(common.h).
- 접속 기록은 모달 창으로 구현(트리 새 항목/로그 탭은 아님) — 필요하면 페이지로 승격 가능. 국기는 아직 없음(텍스트 표시, 다음 후보).
- 미검증: Windows 컴파일·실행(창 레이아웃, 목록 체크 동작, IPC 조회).

## v1.5 추가 - 로그 화면 멈춤 수정 · 트레이 아이콘 상태 · 현재 속도 (2026-12-23)
- 원인(업로드 중 로그 화면에서 다른 메뉴 클릭 안 됨): LogMsg 한 줄마다 PostMessage(WM_APP_LOG) → 처리 때마다 편집 상자 EM_SETSEL + EM_REPLACESEL 2번. 보낸 메시지는 마우스 입력보다 먼저 처리되므로 로그가 많으면 입력이 굶음.
- 수정: 로그를 util.c 대기열(`Log_UiPush`, 원형 4096줄, 넘치면 오래된 줄 버림)에 넣기만 하고, main.c 가 100ms 타이머(TIMER_LOG, WM_TIMER 는 입력보다 후순위)로 최대 300줄씩 꺼내 `LogPage_AppendMany` 로 한 번에 붙임(편집 상자 갱신 1회). 서비스 연결 시 ipc.c 폴링도 같은 대기열 사용. 버린 줄이 있으면 "(화면이 바빠 N줄 생략)" 표시(파일 로그·서비스 로그에는 영향 없음). WM_APP_LOG 처리 코드는 남겨 둠(미사용).
- 트레이 아이콘: 정지=기존 stop, 대기=기존 초록, 접속 있음(세션>0)=파랑(res\conn.ico), 전송 중=파랑+빨간 점(res\xfer.ico, IDI_RUN_CONN 103 / IDI_RUN_XFER 104). 아이콘은 run.ico 를 PIL 로 색상 변환해 만듦(7개 크기). 전송 중 = 최근 1초 사이 누적 바이트가 늘었음, 2틱 유지. 툴팁에 속도 표시.
- 속도: main.c Speed_Tick(1초 타이머)이 누적 다운/업 바이트의 증가량으로 계산(서비스 연결 시 Eng_GetStats 값 사용). 표시 위치: 로컬 서버 화면 "현재 속도", 상태바 "↓ 누적 (속도/s)  ↑ ...", 트레이 툴팁. `Main_GetSpeed`.
- 미검증: Windows 빌드·실행, 큰 업로드 중 로그 화면에서 메뉴 이동, 아이콘 모양(16px)·색.
