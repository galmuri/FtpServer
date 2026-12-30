# FtpServer

개인용 Windows FTP 서버. 순수 Win32 API + Winsock2 + C 로 작성 (MFC/ATL 없음, 외부 라이브러리 없음).
UI 구성은 Serv-U 6.x 를 참고했습니다. (The UI layout is based on Serv-U 6.x.)

## 주요 기능
- 사용자 / 그룹, 디렉터리 접근 규칙(상속, `%USER%` 치환), IP 접근 규칙, 속도·세션 제한
- 명시적 FTPS (AUTH TLS, Windows Schannel, 자체 서명 인증서 자동 생성)
- Windows 서비스 모드: 서비스가 서버를 실행하고 관리 창은 이름 있는 파이프로 연결 (창을 닫아도 서버 유지)
- 국가별 접속 차단 (GeoIP, 허용/차단 국가 선택, 목록 자동 갱신, 접속 기록 창)
- 설정 백업/복원, 프로그램 업데이트·되돌리기 (`dist\update.bat`, `dist\rollback.bat`)
- 트레이 아이콘 상태 표시(정지/대기/접속/전송), 현재 업·다운로드 속도 표시
- 가상 경로, 이어받기/이어올리기, MLSD/MLST, UTF-8 파일 이름, 무차별 대입 차단

## 빌드
Visual Studio 2015 (v140), `FtpServer.sln` → Release / x64 (또는 x86) → 빌드.
결과: `bin\x64\Release\FtpServer.exe` (정적 CRT, exe 하나로 배포).
"Windows SDK 8.1 을 찾을 수 없음" 이 나오면 프로젝트의 *솔루션 대상 변경* 으로 설치된 SDK 를 고르세요.

> 소스(.c/.h)는 UTF-8 (BOM), `FtpServer.rc` 는 UTF-16LE 입니다. 한글이 깨지지 않도록 그대로 두세요.

## 문서
- [docs/MANUAL.txt](docs/MANUAL.txt) - 사용 설명서 (설정, FTPS, 서비스, 가상 경로, GeoIP, 업데이트)
- [docs/DEVNOTES.md](docs/DEVNOTES.md) - 설계·개발 노트

## 주의
- `FtpServer.ini` 에는 사용자 비밀번호 해시(SHA-256+salt)가 들어 있으므로 저장소에 올리지 마세요 (`.gitignore` 에 포함).
- 개인 용도로 만든 프로그램이며 보안 감사를 받지 않았습니다. 인터넷에 직접 노출하기보다 VPN 경유를 권장합니다.
- TLS 1.3 은 Windows 11 에서 아직 검증하지 않았습니다.

## 라이선스 / 고지
- 라이선스: (미정 - 저장소 소유자가 `LICENSE` 파일을 추가하세요)
- 국가 데이터: [IP to Country Lite](https://db-ip.com) by DB-IP.com, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
