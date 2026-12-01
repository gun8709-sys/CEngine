# 동영상 재생 · 패키징 압축

## 가져오기

- 콘텐츠 브라우저 **가져오기**(또는 끌어다 놓기, MCP `asset_import`)에서 `.mp4 .m4v .mov .wmv .avi` 를 고른다.
  원본 파일이 현재 폴더로 복사되고, 그 옆에 동영상 애셋 `<이름>.video` 가 생긴다. 사운드와 같은 방식이다.
- 가져올 때 해상도·길이·fps·소리 여부를 읽어 애셋의 **정보** 항목에 적어 둔다.
- 디코딩·인코딩은 Windows 에 들어 있는 Media Foundation 을 쓴다 (추가 라이선스 없음).
  - H.264·H.265(코덱 설치 시)·MPEG-4·WMV·MJPEG 영상, AAC·MP3·PCM·WMA 소리를 읽는다.
  - 다른 플랫폼은 아직 재생하지 않는다 (경고 로그만 남김).

## 재생: VideoPlayer 컴포넌트

| 속성 | 설명 |
|---|---|
| 동영상 | 동영상 애셋 |
| 시작 시 재생 · 반복 · 볼륨 · 재생 속도 | 애셋의 반복·볼륨과 합쳐진다 (반복은 OR, 볼륨은 곱). 재생 속도를 바꿔도 소리는 1배속 |
| 그릴 곳 | 자동: UIImage 가 있으면 UIImage, 없으면 MeshRenderer |
| | Mesh: MeshRenderer 의 베이스 컬러 자리에 조명 없이 그린다 |
| | UIImage: UIImage 텍스처 자리에 그린다. 패널 색으로 물들이지 않는다 |
| 에디터에서 미리보기 | 플레이하지 않아도 뷰포트에서 재생 |

- 애셋 Details 의 **씬에 배치**를 누르면 세워 둔 평면 화면이 만들어진다. 화면 비율은 동영상에 맞춰지고, VideoPlayer 의 미리보기가 켜진다.
- 전체 화면 컷신은 UI 캔버스의 UIImage(패널) 오브젝트에 VideoPlayer 를 붙여서 만든다.
- 스크립트 API: `Play()` `Stop()` `Pause(bool)` `IsPlaying()` `Time()` `FirstFrameMs()`
- 디코딩은 영상 스레드와 소리 스레드가 각각 맡는다.
  - 영상은 최대 4프레임, 소리는 0.5초를 미리 디코딩해 둔다.
  - 메인 스레드는 재생 시각에 맞는 프레임만 텍스처로 올린다. 디코딩이 늦으면 그 프레임은 건너뛴다.
  - 렌더러는 동영상 텍스처를 한 번만 만들고, 이후에는 내용만 올린다 (`TextureAsset::dynamic`, 업로드 버퍼 재사용).
- 첫 프레임이 나오면 `Video` 로그에 `첫 프레임 WxH — 열기부터 N ms` 를 남긴다.

## 패키징 압축

동영상 애셋의 **패키징** 항목에서 정한다. 에디터에서는 언제나 원본을 재생한다.

| 압축 | 내용 |
|---|---|
| None | 원본 그대로 복사 |
| Balanced (기본) | H.264 High, 약 0.08 bit/픽셀 (1080p30 ≈ 5 Mbps), 해상도 유지 |
| Small | H.264 High, 약 0.045 bit/픽셀, 최대 높이 720 (720p30 ≈ 1.2 Mbps) |

- **최대 높이**를 지정하면 그 높이로 줄인다 (가로세로 비율 유지, 짝수 크기).
- 소리는 AAC 96·128·160·192 kbps 로 다시 압축한다. 원본이 44.1/48 kHz·2채널 이하가 아니면 소리를 뺀다 (경고 로그).
- 압축본이 원본보다 크거나 압축에 실패하면 원본을 그대로 넣는다.
- 패키지 안의 `.video` 는 압축본(`<이름>.mp4`)을 가리키도록 고쳐진다.
- **로드 시간**: B 프레임을 쓰지 않고 GOP 를 2초로 짧게 잡는다. 그래서 열자마자 첫 프레임을 디코딩할 수 있고, 반복·탐색도 빠르다.
  - 패키징할 때 원본과 압축본의 "열기 + 첫 프레임" 시간을 각각 3번 재고 가장 짧은 값을 로그에 남긴다.
  - 압축본이 원본의 1.5배 + 30 ms 를 넘으면 경고 로그를 남긴다.
- 인코딩에는 하드웨어 인코더가 있으면 그것을 쓴다. 12초 1080p 영상이 약 1초 걸린다.
- `MF_MPEG4SINK_MOOV_BEFORE_MDAT` 은 쓰지 않는다. 이 옵션을 켜면 파일이 깨졌다. moov 가 파일 끝에 있어도 로컬 파일의 첫 프레임 시간은 원본보다 짧았다.
- 애셋 Details 의 **패키징 압축 미리 시험** 버튼(MCP `video_pack_test`)은 `Saved/VideoPack/` 에 압축본을 만들어 용량과 로드 시간을 미리 보여 준다.
- 지금은 Windows 패키징에서만 압축한다. Android·iOS 스크립트는 원본을 복사한다.

### 측정 (12초 1920x1080 30fps H.264 CRF10 + AAC 320k, 65.1MB)

| | 용량 | 해상도·비트레이트 | 패키지 게임 첫 프레임 (3회) |
|---|---|---|---|
| None (원본) | 65.1MB | 1920x1080, 45 Mbps | 126 · 127 · 149 ms |
| Small | 2.0MB (3%) | 1280x720, 1.2 Mbps | 96 · 99 · 99 ms |
| Balanced (미리 시험) | 8.0MB (12%) | 1920x1080, 5 Mbps | 에디터 측정 79ms → 71ms |

## MCP

- `asset_import` (동영상 파일), `asset_select`, `asset_place`, `asset_set_properties` (`compression`: None/Balanced/Small, `maxHeight`, `audioKbps`)
- `video_player_status {"id"}` → `playing`·`time`·`hasFrame`·`width`·`height`·`revision`(올린 프레임 수)·`firstFrameMs`·`drawsOnMesh`·`drawsOnUI`
- `video_pack_test {"guid", "compression"?, "maxHeight"?}` → 용량 전후·해상도·kbps·인코딩 시간·첫 프레임 ms 전후·`loadTimeOk`
- 시험: `tools/video/test_video.ps1` · 시연: `tools/video/record_video_demo.ps1`
