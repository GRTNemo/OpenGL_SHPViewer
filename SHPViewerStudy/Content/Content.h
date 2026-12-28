#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "World/WorldScene.h"
#include "Content/Physics.h"

class WorldMode;
class ContentHost;

// 마우스로 한 일
enum class MouseAction {
	Down,   // 버튼을 누름
	Up,     // 버튼을 뗌
	Move,   // 움직임
	Wheel,  // 휠을 굴림
	Cancel  // 다른 창으로 옮기는 등으로 누르고 있던 마우스를 놓침. Up 대신 옴
};
struct MouseEvent
{
	MouseAction action = MouseAction::Move;
	bool      isLeft = true;     // 왼쪽 버튼인지 (Down, Up, Cancel)
	double    wheel  = 0.0;      // 굴린 칸 수. 위로 굴리면 양수 (Wheel)
	glm::vec2 position{ 0.0f };  // 화면 위치 (-1 ~ 1, 위가 +1)
};

// 지도 위에서 돌아가는 콘텐츠 하나. 새 콘텐츠는 이 클래스를 물려받은 .cpp 파일을 Content 폴더에 하나 추가하고
// 끝에 RegisterContent를 적으면 "콘텐츠" 탭 목록에 나타난다. 엔진 쪽 코드는 고치지 않는다
class Content
{
public:
	virtual ~Content() = default;
	virtual void Start(ContentHost& host) = 0;                                               // 시작 단추를 눌렀을 때
	virtual void Update(ContentHost& host, double seconds) {}                                // 매 프레임. seconds: 지난 시간
	virtual bool OnClick(ContentHost& host, const World::PickResult& pick) { return false; } // 지도를 눌렀을 때. true면 건물 정보 창을 열지 않음
	// 지도 위에서 마우스를 쓸 때마다. true면 카메라가 움직이지 않음. Down에서 true면 뗄 때까지 콘텐츠가 가져가고 OnClick도 부르지 않음
	// 이 안에서 알림 창을 띄우면 그 사이에 Cancel이 올 수 있음
	virtual bool OnMouse(ContentHost& host, const MouseEvent& mouse) { return false; }
	virtual void OnPanel(ContentHost& host, int32_t id) {}                                   // 화면에 붙인 단추(World::Panel의 isButton)를 눌렀을 때
	// 키를 누르거나 뗐을 때. 글자는 'E', 그 밖에는 VK_SPACE처럼. 누르고 있는 동안은 host.IsKeyDown으로 확인
	virtual void OnKey(ContentHost& host, int32_t key, bool isDown) {}
	virtual void OnContact(ContentHost& host, const ContactEvent& contact) {}                // 물체끼리 닿거나 떨어졌을 때, 감지 영역에 들어오거나 나갔을 때
	virtual void OnButton(ContentHost& host, int32_t index) {}                               // SetButtons로 만든 단추를 눌렀을 때
	virtual void Stop(ContentHost& host) {}                                                  // 끝낼 때. 물체·물리·카메라 설정은 host가 되돌림
};

// 시작하기 전에 고르는 설정 하나
struct ContentOption
{
	std::string  id;                   // 코드에서 찾을 때 쓰는 바뀌지 않는 이름
	std::wstring name;                 // 화면에 보이는 이름
	std::vector<std::wstring> choices; // 고를 수 있는 것
	int32_t      choice = 0;           // 처음에 골라 둔 것 (choices의 번호)
};

// 콘텐츠 목록의 한 줄
struct ContentInfo
{
	std::string  id;                                // 바뀌지 않는 이름
	std::wstring name;                              // 목록에 보이는 이름
	std::wstring description;                       // 시작할 때 처음 보여 주는 설명
	std::function<std::unique_ptr<Content>()> make; // 콘텐츠를 새로 만드는 함수
	std::vector<ContentOption> options;             // 시작하기 전에 고르는 설정 (최대 4개)
};
std::vector<ContentInfo>& GetContentList();  // 등록된 콘텐츠 (이름 순)
int32_t FindContent(const std::string& id); // 목록의 번호. 없으면 -1

// 전역 변수로 하나 만들면 프로그램이 시작될 때 콘텐츠를 목록에 넣음
struct RegisterContent
{
	RegisterContent(const char* id, const wchar_t* name, const wchar_t* description, std::function<std::unique_ptr<Content>()> make,
		std::vector<ContentOption> options = {});
};

// 사용자가 카메라를 움직이는 방법
enum class CameraControl {
	Free,       // 자유
	LookAround, // 제자리에서 둘러보기만
	Locked,     // 조작 막음
	Follow      // 물체를 따라다님 (ContentHost::Follow로 시작)
};

// 콘텐츠가 엔진을 쓰는 창구
class ContentHost
{
public:
	explicit ContentHost(WorldMode& world) : m_world(world) {}

	// ---- 지도와 카메라 ----
	World::WorldScene&    GetScene();
	World::WorldSettings& GetSettings(); // 지도 종류, 시각, 그릴 범위 등. 바꾼 뒤 GetScene().ApplySettings()
	void SetArea(double west, double south, double east, double north, int32_t maxZoom = 19); // 필요한 타일만 읽도록 범위와 가장 자세한 줌을 정함
	// 카메라를 바로 옮기거나 날아가게 함. 물체를 따라가던 것은 끝남. height: 해발(m), tilt: 0 아래 ~ 90 수평
	void SetCamera(double longitude, double latitude, double height, double heading, double tilt);
	// onArrive: 도착하면 부르는 함수. seconds가 0이어도 다음 프레임에 부름
	void FlyTo(double longitude, double latitude, double height, double heading, double tilt, double seconds, std::function<void()> onArrive = nullptr);
	// 그 지점을 distance만큼 떨어져서 바라봄
	void FlyAround(double longitude, double latitude, double distance, double heading, double tilt, double seconds, std::function<void()> onArrive = nullptr);
	void SetControl(CameraControl control);
	// 물체 가운데에서 lookHeight 위를 distance만큼 떨어져 바라보며 따라감. 끌면 둘러보고 휠로 거리 조절. 벽에 가리면 앞으로 당김. SetControl로 끝냄
	void Follow(int32_t shapeId, double lookHeight, double distance, double heading, double tilt);
	float GetGroundHeight(double longitude, double latitude); // 가장 자세한 지형으로 계산한 땅 높이

	// ---- 거리와 방위 (타원체 기준) ----
	static double GetDistance(const glm::dvec2& from, const glm::dvec2& to);            // 두 경위도 사이의 땅 위 거리(m)
	static double GetAzimuth(const glm::dvec2& from, const glm::dvec2& to);             // 북쪽이 0, 시계 방향
	static glm::dvec2 GetMovedLonLat(const glm::dvec2& from, double azimuth, double distance); // 그 방위로 distance(m)만큼 간 곳. 음수면 반대쪽
	static glm::dvec3 GetOffset(const glm::dvec3& from, const glm::dvec3& eastNorthUp); // 그 자리의 동·북·위로 몇 m 옮긴 곳 (수 km 안에서)
	static std::vector<glm::dvec3> GetPath(const glm::dvec2& from, double azimuth, double distance, double height, int32_t count); // 선을 그릴 점들

	// ---- 올리는 것과 물리 ----
	World::Objects&        GetItems();  // 여기서 물체를 지우면 물리 계산에서도 빠짐
	World::BuildingStyles& GetStyles(); // 건물별 색·숨김. 콘텐츠를 시작할 때는 비어 있고, 끝나면 전 상태로 돌아감
	Physics&               GetPhysics() { return m_physics; }

	// ---- 키보드 ----
	bool IsKeyDown(int32_t key) const { return key >= 0 && key < 256 && m_isKeyDown[key]; }
	glm::dvec2 GetMoveInput() const; // WASD나 화살표 키로 가려는 쪽 (오른쪽, 앞). 길이 0 또는 1

	// ---- 마우스 ----
	bool IsMouseDown(bool isLeft = true) const { return m_isMouseDown[isLeft ? 0 : 1]; }
	glm::vec2 GetMousePosition() const { return m_mousePosition; }    // 화면 위치 (-1 ~ 1, 위가 +1). 화면 단추를 누르고 있는 동안에는 바뀌지 않음
	int32_t PickShape(const glm::vec2& position);                     // 그 화면 위치에 보이는 물체의 번호. 산이나 건물에 가렸거나 없으면 0
	// 그 화면 위치가 가리키는, 높이가 해발 height(m)인 곳. 하늘을 가리키면 false
	bool GetPointAt(const glm::vec2& position, double height, glm::dvec3& lonLat);

	// ---- 왼쪽 패널 ----
	void SetMessage(const std::wstring& text);
	void SetButtons(const std::vector<std::wstring>& names); // 최대 5개
	int32_t GetOption(const std::string& id) const;          // 시작하기 전에 고른 설정 (choices의 번호). 없는 id면 0

	// ---- 프로그램이 부르는 부분 ----
	bool Run(size_t index, const std::vector<int32_t>& choices = {}); // 목록의 index번째 콘텐츠를 시작. choices: 설정마다 고른 번호. 모자라면 처음 값
	void Stop(const std::wstring& reason = L""); // 콘텐츠가 스스로 끝낼 때도 부름. reason: 끝난 뒤 왼쪽 패널에 남길 글
	bool IsRunning() const { return m_content != nullptr; }
	void Update(double seconds);
	bool OnClick(const World::PickResult& pick);
	void OnButton(int32_t index);
	void OnKey(int32_t key, bool isDown);
	bool OnMouse(const MouseEvent& mouse); // 콘텐츠가 썼으면 true
	void OnPanel(int32_t id);
	void ReleaseKeys();     // 다른 창으로 옮겨 키를 뗀 것을 알 수 없을 때
	// 검사 모드: 따라가는 물체가 그 지점에 닿을 때까지 카메라를 돌리며 W를 누름 (limit: 최대 초)
	std::string TestWalk(double longitude, double latitude, double limit);

	std::function<void(const std::wstring&)>              m_onMessage; // 왼쪽 패널의 글을 바꿀 때
	std::function<void(const std::vector<std::wstring>&)> m_onButtons; // 왼쪽 패널의 단추를 바꿀 때
	std::function<void()>                                 m_onStop;    // 콘텐츠가 끝나 설정을 되돌린 뒤

private:
	// 카메라의 위치와 방향
	struct Pose
	{
		double longitude, latitude;
		double height;  // 해발 (m)
		double heading; // 바라보는 방위 (도)
		double tilt;    // 0 아래 ~ 90 수평
	};

	// 날아가는 중인 카메라
	struct Flight
	{
		Pose   from, to;                // 출발한 곳과 도착할 곳
		double seconds = 0.0;           // 걸리는 시간 (초)
		double elapsed = 0.0;           // 지난 시간 (초)
		double hop     = 0.0;           // 가운데에서 더 올라가는 높이 (m)
		std::function<void()> onArrive; // 도착하면 부를 함수
		bool   isActive = false;        // 날아가는 중인지
	};

	// 물체를 따라다니는 카메라
	struct Following
	{
		int32_t shapeId      = 0;    // 따라가는 물체 번호. 0이면 따라가지 않음
		double  lookHeight   = 0.0;  // 물체 가운데에서 바라보는 곳까지의 높이 (m)
		double  seenDistance = 0.0;  // 벽에 가려 당긴 것을 반영한 지금 거리 (m)
		double  baseHeight   = 0.0;  // 조금 늦게 따라가는 바라보는 곳의 해발 (m)
		bool    isFirst      = true; // 첫 프레임이면 늦추지 않고 바로 맞춤
	};

	void Apply(const Pose& pose);                 // 카메라를 바로 옮김
	void UpdateFollow(double seconds);            // 따라가는 카메라를 한 프레임 옮김
	void EndFollow();                             // 물체를 따라가고 있으면 끝냄
	void CheckGlobe();                            // 사용자가 평면·지구를 바꿨으면 기억
	void Call(const std::function<void()>& work); // 콘텐츠의 함수를 부름. 오류가 나면 콘텐츠를 끝냄

	WorldMode& m_world;                       // 3D 지도 화면
	std::unique_ptr<Content> m_content;       // 실행 중인 콘텐츠. 없으면 nullptr
	std::vector<ContentOption> m_options;     // 실행 중인 콘텐츠의 설정. choice는 고른 번호
	int32_t   m_callDepth       = 0;          // 콘텐츠의 함수가 실행되는 중이면 0보다 큼
	bool      m_isStopRequested = false;      // 콘텐츠의 함수가 끝나면 콘텐츠를 끝낼지
	std::wstring m_stopReason;                // 끝낼 때 왼쪽 패널에 남길 글
	Physics   m_physics;                      // 물리 계산
	Flight    m_flight;                       // 날아가는 카메라
	Following m_following;                    // 따라다니는 카메라
	bool      m_isKeyDown[256]  = {};         // 키 번호마다 누르고 있는지
	bool      m_isMouseDown[2]  = {};         // 왼쪽, 오른쪽 버튼을 누르고 있는지
	glm::vec2 m_mousePosition{ 0.0f };        // 마지막 마우스 위치 (-1 ~ 1)
	World::WorldSettings  m_savedSettings;    // 콘텐츠를 시작하기 전의 지도 설정
	World::BuildingStyles m_savedStyles;      // 콘텐츠를 시작하기 전의 건물 색·숨김
	Pose      m_savedPose{};                  // 콘텐츠를 시작하기 전의 카메라
	double    m_savedFovY       = 45.0;       // 콘텐츠를 시작하기 전의 시야각 (도)
	double    m_savedClearance  = 0.0;        // 물체를 따라가기 전의 카메라 최소 높이 (m)
	bool      m_wasGlobe        = false;      // 콘텐츠를 시작할 때 지구였는지
	bool      m_isGlobe         = false;      // 콘텐츠가 마지막으로 두고 간 평면·지구 설정
};
