# Steam DLL 두는 곳

Steamworks SDK(https://partner.steamgames.com — Valve 계정으로 받음)의
`sdk/redistributable_bin/win64/steam_api64.dll` 을 이 폴더에 복사하면 에디터·패키징이 자동으로 사용한다.
(또는 프로젝트 설정 > Steamworks SDK 폴더 지정)

SDK 자체는 Valve 배포 조건 때문에 저장소에 넣지 않는다. DLL 은 게임과 함께 배포 가능(Steamworks 약관).
