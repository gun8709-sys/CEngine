# 패키지 콘텐츠 보호 조사 (라이선스 확인 포함)

목표: 패키징한 게임의 콘텐츠가 원본 그대로 노출되거나 바뀌지 않게 막는다. 상업용으로 써도 문제없는 라이선스와 공개 표준만 쓴다.

전제: 복호 키가 실행 파일 안에 있어야 하므로 완벽한 보호는 불가능하다. 목표는 **손쉬운 추출을 막고, 변조를 확실히 검출하는 것**이다.

## 1. 표준·논문 (공개 문서, 개념 사용 자유)

| 기술 | 출처 | 용도 | 비고 |
|---|---|---|---|
| AES-GCM | NIST SP 800-38D (미국 정부 공개 문서) | 암호화 + 무결성 | 하드웨어 가속(AES-NI) |
| ChaCha20-Poly1305 | IETF RFC 8439 | 암호화 + 무결성 | 모바일처럼 AES 가속이 없는 기기에서 빠름 |
| Ed25519 서명 | RFC 8032, Bernstein 외 2011 | 패키지 목차 서명 | 공개 키만 exe에 들어가므로 서명 위조 불가 |
| HKDF | RFC 5869 | 파일별 키 유도 | 파일마다 다른 키 |
| BLAKE2b / SHA-256 | RFC 7693 / FIPS 180-4 | 파일 해시 | |

특허: AES-GCM·ChaCha20-Poly1305·Ed25519·HKDF 모두 알려진 특허 제약이 없다.
**제외**: 화이트박스 암호(Chow 외 2002)는 특허가 얽혀 있고 공개 구현들도 깨진 사례가 많아 쓰지 않는다.

## 2. 라이브러리 후보

| 라이브러리 | 라이선스 | 상업 사용 | 판단 |
|---|---|---|---|
| Monocypher 4.x | CC0-1.0 또는 BSD-2-Clause 선택 | 가능 | **채택 후보 1**: 파일 2개, ChaCha20-Poly1305·Ed25519·BLAKE2b 포함, 모든 플랫폼 동일 |
| libsodium | ISC | 가능 | 기능은 같으나 빌드가 무겁다 |
| Mbed TLS | Apache-2.0 (GPL-2.0 선택도 있음, Apache로 사용) | 가능 | 크고 필요 이상 |
| Windows CNG (BCrypt) | OS API | 라이선스 문제 없음 | Windows 전용이라 모바일에서 따로 필요 |
| OpenSSL 3.x | Apache-2.0 | 가능 | 지나치게 큼 |
| zstd / LZ4 | BSD (zstd는 BSD/GPLv2 중 BSD로 사용) / BSD-2 | 가능 | 암호화 전 압축용 |

결론: **Monocypher(BSD-2-Clause로 사용) + zstd(BSD)**. 채택 시 `THIRD_PARTY_LICENSES.md`에 기록한다.

## 3. 웹 전체 조사 결과 (엔진·오픈 소스 사례, 개념만 참고)

| 사례 | 방식 | 배울 점 |
|---|---|---|
| Unreal (공식 문서, oneoddsock 블로그) | pak 목차·데이터 AES 암호화, RSA 서명. 4.22부터 OpenSSL 사용 | 목차만 암호화해도 비용 적고 효과 큼. 암호화하면 패치 차분 효율이 떨어짐 |
| CryEngine (공식 문서) | 서명 또는 암호화 중 선택. 파일 이름도 서명에 포함 | 이름 바꾸기·바꿔치기까지 막으려면 경로를 서명·인증 데이터에 넣는다 |
| Godot (공식 문서, itch.io·alicegg 글) | PCK를 AES-256으로 암호화, 키는 직접 빌드한 템플릿에 컴파일. 파일별 MD5 | 키가 바이너리에 있다는 한계를 공식 문서도 인정. 키를 엔진 템플릿 빌드에 넣는 흐름은 우리 프로젝트 빌드와 같다 |
| Unity Addressables (포럼·HiKit 예제·Sharp Edges 글) | 사용자 정의 AssetBundle Provider에서 복호화. 스트림은 임의 위치 읽기가 돼야 함 | 앞에서부터만 풀리는 방식은 부분 읽기와 맞지 않는다 → 파일(또는 청크) 단위 AEAD |
| AssetVeil (C++17, GitHub) | v2: 암호화마다 새 24바이트 논스, 헤더·경로·크기·논스까지 인증 | v1의 논스 재사용·약한 변환이 실제 문제였다 → 논스 재사용 금지, 메타데이터도 인증 |
| DingoEngine PR #167 | ChaCha20, 게임별 키를 헤더에 나눠·가려 저장 | 우리 계획과 같은 규모의 선례 |
| repak (Rust) | UE pak 읽기 도구, AES 키를 인자로 받음 | 배포된 게임에서 키가 결국 노출될 수 있다는 근거. 목표는 "쉬운 추출 방지 + 변조 검출" |
| PhysicsFS (zlib 라이선스) | 아카이브 파일 시스템 | 구버전(0.1.9 미만)은 LGPL, 7z 지원은 LZMA SDK 별도 확인 필요. 우리는 쓰지 않음 |

결론
- 업계 공통: **목차 암호화 + 파일 데이터 암호화 + 서명(경로 포함)**, 키는 빌드 시 바이너리에 포함.
- AEAD(ChaCha20-Poly1305 / AES-GCM), 파일마다 고유 논스, 경로·크기를 인증 데이터에 포함.
- 패치 크기 문제: 파일 단위로 암호화해 바뀐 파일만 달라지게 한다.

출처
- https://dev.epicgames.com/documentation/en-us/unreal-engine/packaging-projects?application_version=4.27
- https://www.oneoddsock.com/2018/03/07/signing-unreal-pak-files/
- https://www.cryengine.com/docs/static/engines/cryengine-5/categories/23756813/pages/26872064
- https://docs.godotengine.org/en/stable/engine_details/development/compiling/compiling_with_script_encryption_key.html
- https://itch.io/blog/1395527/encrypting-and-securing-a-godot-game-what-works-what-doesnt
- https://alicegg.tech/2026/04/03/godot-encryption
- https://discussions.unity.com/t/assetbundle-encryption/758263
- https://github.com/HiKit/AddressableAESEncrypt
- https://sharpedges.dev/protect-unity-game-assets/
- https://github.com/zsuzuki/AssetVeil
- https://github.com/KingoBoiii/DingoEngine/pull/167
- https://github.com/trumank/repak
- https://icculus.org/physfs/
- 라이선스: https://monocypher.org/ , https://layers.openembedded.org/layerindex/recipe/423462/ , https://github.com/facebook/zstd/blob/dev/LICENSE , https://github.com/facebook/zstd/issues/3717

라이선스 확인 결과
- Monocypher: `BSD-2-Clause OR CC0-1.0` (OpenEmbedded·Debian 표기 일치). 최신 릴리스 4.0.3 이후 master에 상수 시간 비교 수정(55158d37)이 있어 그 수정까지 포함해 들여온다.
- zstd: `BSD-3-Clause OR GPL-2.0`, 유지보수자가 "둘 중 선택" 확인. BSD로 사용하고 저작권 고지 포함, Meta 이름 홍보 사용 금지. 특허 조항은 1.3.1에서 제거됨.

미조사: 코드 난독화 관련 웹 검색은 이번 세션 안전 필터에 막혀 결과를 얻지 못했다.

## 4. 적용 계획

1. 패키징: `content/` → 묶음 파일 `content.cepak` (파일별 zstd 압축 → ChaCha20-Poly1305 암호화, 파일 키는 HKDF식 BLAKE2b 유도)
2. 목차: 파일 이름·위치·크기·해시. 목차 전체를 암호화하고 Ed25519로 서명
3. 키: 빌드마다 새로 만들고 exe 안에 나눠 넣는다. 서명용 비밀 키는 패키지에 넣지 않는다.
4. 엔진: 파일 읽기 계층이 묶음 파일을 먼저 찾는다. 해시나 서명이 맞지 않으면 로드를 거부하고 로그를 남긴다.
5. 단계 설정: Shipping은 항상 켬, Development는 선택, Debug는 끔
6. 검증 (우리 패키지 대상 자동 시험)
   - 묶음 파일 안에 원본 파일 이름·내용이 평문으로 보이지 않는지 검사
   - 바이트 하나를 바꾼 묶음 파일, 다른 빌드의 묶음 파일, 잘린 묶음 파일을 로드하면 거부되는지
   - Shipping exe에 디버그 문자열·심볼이 남지 않는지

## 5. 도입 대상 평가 조사

### Monocypher
- 2020년 Cure53이 3.1.1을 감사했다(OTF 지원, 2명·6일). 높음·치명 등급 문제는 없었다. 보고서는 코드가 "매우 깔끔하고 보안에 집중한다"고 평했다. 지적 사항은 3.1.2에서 고쳤다.
- 한계
  - 4.x는 감사를 받지 않았다.
  - 잘못 쓰기 어렵게 막아 주는 API가 없다. 논스는 사용자가 관리해야 하고, 감사 지적 MON-01-002가 이 문제인데 "고치지 않음"으로 남았다.
  - 데스크톱 속도가 libsodium의 약 절반이다(SIMD를 쓰지 않음).
- 업계 평가: "데스크톱·서버는 libsodium, 제약 환경은 Monocypher". 둘은 서로 호환된다.
- 판단: 계속 쓴다. 파일 2개뿐이고, 모바일까지 같은 코드로 동작하며, 감사도 받았다. 논스는 아래 규칙으로 엔진이 직접 만들고 사용자 API에는 드러내지 않는다. 복호 속도를 재서 로딩 병목이면 libsodium(ISC)으로 바꾼다. 두 라이브러리의 알고리즘이 같아 파일 형식은 그대로 유지된다.

### zstd
- 공식 수치(1.5.7): -1 단계에서 압축률 2.9, 복호 1550 MB/s. LZ4는 압축률 2.1, 복호 3850 MB/s.
- 게임 개발 사례(ph3at): 원래 LZ4를 썼다. 사전(dictionary)을 쓴 zstd가 LZ4보다 빠르고 크기는 1/4 미만이어서 자체 애셋 형식에 도입했다.
- 판단: zstd로 간다. 작은 파일이 많은 콘텐츠는 사전 학습을 나중 과제로 둔다.

### 콘텐츠 암호화 자체에 대한 평가 (UE 포럼, Godot 개발 글, itch.io)
- 공통 의견: 키가 게임 안에 있으므로 "가벼운 추출을 막는 과속 방지턱"이다. 게임 복제를 막지는 못한다.
- UE 공식 문서
  - 목차만 암호화: 실행 비용이 거의 없다. 효과 대비 가장 좋다.
  - 데이터 전체 암호화: 파일 읽기 성능이 떨어지고, 엔트로피가 높아져 패치 크기가 커진다.
- Godot 개발 글: 완벽하진 않지만 "스크립트 복붙"에서 "실제로 작업해야 하는" 수준으로 장벽을 높인다. 흥행작이나 홍보 중인 게임에 권장한다.

### 계획 수정
1. 기본값(Shipping): 목차 암호화 + 서명(경로·크기 포함) + 파일 데이터 암호화
2. 패치 크기 대응
   - 파일 단위로 처리해 내용이 같은 파일은 빌드가 달라도 결과 바이트가 같게 한다.
   - 콘텐츠 키는 프로젝트 단위로 고정하고 빌드마다 바꾸지 않는다. 빌드마다 새로 만드는 것은 서명 정보뿐이다. 키를 바꾸는 별도 명령을 둔다.
   - 논스는 "경로 + 내용 해시"에서 만든다. 같은 키에서 서로 다른 평문이 같은 논스를 쓰는 일이 없다.
3. 단계 설정에 "데이터 암호화 끔(목차 암호화 + 서명만)"을 둔다. 로딩 속도와 패치 크기를 우선할 때 쓴다.
4. 시험 항목에 복호 속도(MB/s) 측정과 패치 차분 크기(빌드 두 번, 파일 하나만 변경)를 추가한다.

출처
- https://monocypher.org/quality-assurance/audit , https://cure53.de/pentest-report_monocypher.pdf , https://monocypher.org/changelog
- https://monocypher.org/why/ , https://samuellucas.com/Cryptography-Guidelines/ , https://news.ycombinator.com/item?id=23961241
- https://github.com/meta/zstd , https://ph3at.github.io/posts/Asset-Compression/
- https://forums.unrealengine.com/t/security-of-pak-files/469846 , https://jion.in/devlog/godot_pck_encryption
