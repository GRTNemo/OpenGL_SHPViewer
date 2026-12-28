# SHP Viewer

SHP 파일을 열어 보고 편집하는 프로그램에 전국 3D 지도(평면·지구)와, 그 위에서 돌아가는 콘텐츠를 더한 것입니다. C++, MFC, OpenGL ES 3.0(ANGLE)로 만들었습니다.

| 폴더 | 내용 |
|---|---|
| `SHPViewerStudy/App` | 창, 왼쪽·오른쪽 패널, 마우스·키보드 |
| `SHPViewerStudy/Engine` | SHP 읽기와 편집 화면. `Engine/World`는 3D 지도 |
| `SHPViewerStudy/Content` | 3D 지도 위에서 돌아가는 콘텐츠와 물리 |
| `TileConverter` | SHP를 3D 지도용 타일 파일로 바꾸는 프로그램 |
| `Tools/world` | 전 세계 높이와 위성 사진을 타일 파일로 바꾸는 스크립트 |
| `Tools/inspect` | 화면을 정해진 위치에서 자동으로 저장하는 검사 명령 |

## 다른 PC에서 실행하기

저장소에는 코드만 있습니다. SHP, 변환한 타일, 인증키는 올리지 않으므로 따로 준비해야 합니다.

1. Visual Studio(C++ 데스크톱 개발, MFC, 도구 집합 v145)와 [vcpkg](https://github.com/microsoft/vcpkg)를 설치합니다.
2. 라이브러리를 설치합니다. Release는 정적 런타임(`/MT`)을 쓰므로 Jolt는 `x64-windows-static`도 필요합니다.
   ```
   vcpkg install angle proj sqlite3 zlib joltphysics --triplet x64-windows
   vcpkg install joltphysics --triplet x64-windows-static
   ```
3. 헤더만 있는 라이브러리 [glm](https://github.com/g-truc/glm)과 [CDT](https://github.com/artem-ogre/CDT)를 `installed/x64-windows/include`의 `glm`, `CDT` 폴더에 복사합니다.
4. `SHPViewerStudy.vcxproj`와 `TileConverter.vcxproj`에 적힌 vcpkg 경로(`C:\Users\egis\dev\vcpkg`)를 자기 PC의 경로로 바꿉니다.
5. `SHPViewerStudy/Resource/config.sample.ini`를 같은 폴더에 `config.ini`로 복사하고 브이월드 인증키를 적습니다. 키가 없으면 배경 지도 없이 지형과 건물만 나옵니다.
6. 타일 파일 `korea.tiles`, `world.tiles`를 `SHPViewerStudy/TileData`에 넣습니다. 이미 만든 파일을 복사하거나 아래 방법으로 만듭니다.
7. `SHPViewerStudy.slnx`를 열어 x64 Release로 빌드하고 실행합니다.

## 타일 파일 만들기

```
TileConverter <shp 폴더> <결과.tiles> [--box 경도최소 위도최소 경도최대 위도최대] [--threads 개수] [--elevation 고도.bin]
```

shp 폴더 안에 `건물/건물 모음`, `등고선/등고선_모음`, `행정구역/행정구역 모음`이 있어야 합니다. `--box`를 주면 그 범위만 바꿉니다. 원본 SHP는 읽기만 합니다.

건물 SHP를 고쳤을 때는 `--update --box ...`로 그 부근의 건물 타일만 다시 만듭니다. 프로그램의 "3D 지도" 탭에 있는 "이 부근 건물 갱신"이 화면 가운데를 기준으로 같은 일을 합니다. 건물을 지워 레코드 번호가 바뀐 파일은 전체를 다시 변환해야 합니다.

전 세계 지형과 사진은 NOAA ETOPO 2022와 NASA Blue Marble을 내려받아 `Tools/world`의 두 스크립트로 만듭니다. 사용법은 각 파일 맨 위에 있습니다. `world.tiles`가 없어도 프로그램은 돌아가며, 지구 모드에서 한국 밖이 비어 보입니다.

## 콘텐츠 추가하기

`SHPViewerStudy/Content`에 `.cpp` 파일을 하나 만들어 프로젝트에 넣으면 "콘텐츠" 탭 목록에 나타납니다. 엔진 코드는 고치지 않습니다.

```cpp
#include <pch.h>
#include "Content/Content.h"

class Lighthouse : public Content
{
	void Start(ContentHost& host) override
	{
		World::Shape tower;
		tower.kind = World::ShapeKind::Cylinder;
		tower.size = { 20.0f, 20.0f, 80.0f };                      // 동서, 남북, 높이 (m)
		tower.lonLat = { 129.0, 35.05, host.GetGroundHeight(129.0, 35.05) + 40.0 };
		host.GetItems().Add(tower);
		host.FlyAround(129.0, 35.05, 800.0, 0.0, 60.0, 2.0);       // 2초 동안 날아가서 바라봄
		host.SetMessage(L"등대를 세웠습니다.");
	}
};
static RegisterContent s_register("lighthouse", L"등대", L"바닷가에 등대를 세웁니다.", [] { return std::make_unique<Lighthouse>(); });
```

`ContentHost`가 카메라, 땅 높이, 거리와 방위, 물체·선·글자, 화면에 붙인 단추, 마우스와 키보드, 물리, 왼쪽 패널의 글과 단추를 제공합니다. 끝내면 물체와 카메라, 지도 설정을 시작 전으로 되돌립니다. 물리를 쓰는 본보기는 `RollingBall.cpp`입니다.

첫 번째 값 `"lighthouse"`는 바뀌지 않는 이름입니다. 시작하기 전에 고를 설정은 마지막에 적고 `host.GetOption`으로 읽습니다. 고른 번호를 돌려줍니다.

```cpp
static RegisterContent s_register("lighthouse", L"등대", L"바닷가에 등대를 세웁니다.", [] { return std::make_unique<Lighthouse>(); },
	{ { "size", L"크기", { L"작게", L"크게" } } });          // host.GetOption("size")가 0 또는 1
```

### 화면 위 단추와 마우스

`World::Panel` 하나로 글을 담는 판, 누르는 단추, 채워지는 막대를 만듭니다. `position`은 화면 위치(-1 ~ 1), `offset`과 `size`는 픽셀이라 창 크기가 바뀌어도 모서리에서 같은 거리에 있습니다.

```cpp
World::Panel button;
button.position = { 1.0f, 1.0f };        // 오른쪽 위 모서리
button.offset   = { -20.0f, -20.0f };    // 거기서 안쪽으로 20픽셀
button.anchor   = { 1.0f, 1.0f };        // 상자의 오른쪽 위를 그 자리에 맞춤
button.text     = L"다시 하기";
button.isButton = true;
m_restartButton = host.GetItems().Add(button);

void OnPanel(ContentHost& host, int32_t id) override { if (id == m_restartButton) Restart(host); }
```

나중에 바꿀 때는 `host.GetItems().GetPanel(id)`로 `text`, `bar`(막대를 채운 비율), `isVisible` 등을 고칩니다.

마우스는 화면 단추, 콘텐츠, 카메라 순서로 받습니다. `OnMouse`가 `true`를 돌려주면 카메라가 움직이지 않습니다. 누를 때 `true`를 돌려주면 뗄 때까지 콘텐츠가 가져가고 `OnClick`도 부르지 않습니다. 다른 창으로 옮기는 등으로 마우스를 놓치면 `Up` 대신 `Cancel`이 옵니다. 단추가 아닌 판도 누름을 막으므로, 뒤의 지도를 누르게 하려면 `isBlocking`을 끕니다.

```cpp
bool OnMouse(ContentHost& host, const MouseEvent& mouse) override
{
	if (mouse.action != MouseAction::Down) return false;
	m_grabbed = host.PickShape(mouse.position);   // 커서 아래에 보이는 물체. 없으면 0
	return m_grabbed != 0;
}
```

`host.GetPointAt(position, height, lonLat)`은 커서가 가리키는 해발 `height`의 지점을 구합니다. 본보기는 공을 끌었다 놓아 쏘는 `RollingBall.cpp`입니다.

### 레이어와 지구 표현 켜고 끄기

`host.GetSettings()`로 바꾸며, 콘텐츠를 끝내면 시작 전으로 돌아갑니다.

```cpp
World::WorldSettings& settings = host.GetSettings();
settings.layers.Choose("vworld.satellite");       // 배경 지도를 위성 사진으로
settings.layers.Show("korea.building", false);    // 건물 숨기기
settings.layers.ShowOnlyImages({ "world.photo", "vworld.satellite" }); // 지도 그림은 이것만. 사용자가 켜 둔 다른 그림은 끔
settings.layers.SetOpacity("vworld.satellite", 0.5f);
settings.ShowEarth(false);                        // 실제 지구처럼 보이게 하는 것을 모두 끄고
settings.isShowShadow = true;                     // 그림자만 켬
```

| 레이어 이름 | 내용 |
|---|---|
| `world.photo` | 전 세계 사진 |
| `vworld.base`, `vworld.white`, `vworld.midnight`, `vworld.satellite` | 배경 지도. `Choose`로 하나만 고름 |
| `vworld.hybrid` | 지명과 도로 (비치는 그림) |
| `korea.building` | 건물 |

| 지구 표현 | 끄면 |
|---|---|
| `isShowRelief` | 땅이 평평해짐. 걷기, 물리, 높이와 일조 계산도 같은 땅을 씀. 물리를 시작하기 전에 바꿔야 함 |
| `isShowWave` | 바다에 물결과 반사가 없음 |
| `isShowSky` | 하늘 대신 `background` 색. 바다에 비친 해도 없어짐 |
| `isShowDayNight` | 시각과 상관없이 늘 낮 |
| `isShowShadow`, `isShowAmbient`, `isShowFog` | 그림자, 구석 그늘, 안개가 없음 |

새 지도 그림은 코드에서 `World::ImageSource`를 채워 `layers.AddImage`로, 코드를 고치지 않고는 `config.ini`의 `ImageLayer1`로 더합니다.

걸어 다니는 게임은 `Walker` 하나로 시작할 수 있습니다. 본보기는 `WalkToGoal.cpp`입니다.

```cpp
void Start(ContentHost& host) override
{
	host.GetPhysics().Start(host.GetScene(), kLongitude, kLatitude, PhysicsQuality::Game, true);
	m_walker.Start(host, kLongitude, kLatitude, 180.0);                       // 그 자리에 세우고 카메라가 따라감
}
void Update(ContentHost& host, double seconds) override { m_walker.Update(host, seconds); }
void OnContact(ContentHost& host, const ContactEvent& contact) override { /* 감지 영역에 들어오거나 물체에 닿았을 때 */ }
```

건물의 색을 바꾸거나 숨길 때는 `host.GetStyles()`를, 키보드는 `OnKey`와 `host.IsKeyDown`을 씁니다.

## 코드 규칙

새 코드도 처음 만든 SHP 편집 화면의 코드와 같은 규칙을 씁니다.

| 대상 | 규칙 | 예 |
|---|---|---|
| 클래스, 함수 | 대문자로 시작. 함수는 동사로 시작하고, 값을 돌려주면 `Get`, 참·거짓이면 `Is`·`Has` | `BuildQuadTree`, `GetCenter`, `IsInUIPanel` |
| 클래스의 멤버 변수 | `m_`로 시작. 공개된 것도 같음 | `m_visibleNodeIds` |
| 구조체의 멤버 변수 | 접두사 없음 | `recordId` |
| 참·거짓 변수 | `is`, `has`로 시작 | `m_isUpdatePicking` |
| 지역 변수, 매개변수 | 소문자로 시작하고 뜻이 드러나게 풀어 씀. 한 글자는 반복 번호 `i`, `j`와 좌표 `x`, `y`, `z`만 | `childNodeId`, `longitude` |
| 콜백 | `on`으로 시작 | `onGotoLayer`, `m_onStop` |
| 상수 | `k`로 시작 | `kTerrainMaxZoom` |
| 정수 | 크기를 적은 형식 | `int32_t`, `uint8_t` |
| 셰이더 | 유니폼 `u_`, 단계 사이로 넘기는 값 `v_`, 정점 입력 `input~`, 결과 `fragColor` | `u_viewProjection` |
| 중괄호 | 클래스, 구조체, 함수는 다음 줄. `if`, `for`는 같은 줄 | |
| 주석 | 한글. 함수 정의 바로 위에 하는 일을 한 줄로, 멤버 변수와 선언은 오른쪽에 짧게 | `// 데이터 삽입` |
| 줄 | 한 줄에 한 문장. 나란한 선언의 이름, `=`, 주석은 세로로 맞춤 | |

3D 지도는 예전 편집 화면과 이름이 겹치지 않게 `World` 이름공간에 둡니다. 경도와 위도를 함께 담은 값은 `lonLat`이라고 씁니다.

## 자동 검사

```
x64\Release\SHPViewer.exe /inspect=Tools\inspect\world_korea.txt /out=결과폴더
```

명령 파일에 적힌 위치마다 화면을 PNG로 저장하고, 그리는 데 걸린 시간을 `report.txt`에 적습니다.

## 자료 출처

- 건물, 등고선, 행정구역: 국가공간정보 SHP (자료별 이용 조건을 따름)
- 배경 지도, 한국 위성 사진: 브이월드
- 전 세계 높이: NOAA ETOPO 2022
- 전 세계 사진: NASA Blue Marble
