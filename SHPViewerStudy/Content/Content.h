#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "World/WorldScene.h"
#include "Content/Physics.h"

class WorldMode;
class ContentHost;

// 지도 위에서 돌아가는 콘텐츠 하나. 새 콘텐츠는 이 클래스를 물려받은 .cpp 파일을 Content 폴더에 하나 추가하고
// 끝에 RegisterContent를 적으면 "콘텐츠" 탭 목록에 나타난다. 엔진 쪽 코드는 고치지 않는다
class Content
{
public:
	virtual ~Content() = default;
	virtual void Start(ContentHost& host) = 0;                                               // 시작 단추를 눌렀을 때
	virtual void Update(ContentHost& host, double seconds) {}                                // 매 프레임. seconds: 지난 시간
	virtual bool OnClick(ContentHost& host, const World::PickResult& pick) { return false; } // 지도를 눌렀을 때. true면 건물 정보 창을 열지 않음
	virtual void OnKey(ContentHost& host, int32_t key, bool isDown) {}                       // 키를 누르거나 뗐을 때. 글자는 'E', 그 밖에는 VK_SPACE처럼. 누르고 있는 동안은 host.IsKeyDown으로 확인
	virtual void OnContact(ContentHost& host, const ContactEvent& contact) {}                // 물체끼리 닿거나 떨어졌을 때, 감지 영역에 들어오거나 나갔을 때
	virtual void OnButton(ContentHost& host, int32_t index) {}                               // SetButtons로 만든 단추를 눌렀을 때
	virtual void Stop(ContentHost& host) {}                                                  // 끝낼 때. 물체·물리·카메라 설정은 host가 되돌림
};

struct ContentInfo
{
	std::wstring name, description;
	std::function<std::unique_ptr<Content>()> make;
};
std::vector<ContentInfo>& GetContentList(); // 등록된 콘텐츠 (이름 순)

struct RegisterContent
{
	RegisterContent(const wchar_t* name, const wchar_t* description, std::function<std::unique_ptr<Content>()> make);
};

enum class CameraControl { Free, LookAround, Locked, Follow }; // 자유, 제자리에서 둘러보기만, 조작 막음, 물체를 따라다님 (Follow는 ContentHost::Follow로 시작)

// 콘텐츠가 엔진을 쓰는 창구
class ContentHost
{
public:
	explicit ContentHost(WorldMode& world) : m_world(world) {}

	// ---- 지도와 카메라 ----
	World::WorldScene&    GetScene();
	World::WorldSettings& GetSettings();                                 // 지도 종류, 시각, 그릴 범위 등. 바꾼 뒤 GetScene().ApplySettings()
	void SetArea(double west, double south, double east, double north, int32_t maxZoom = 19); // 필요한 타일만 읽도록 범위와 가장 자세한 줌을 정함
	void SetCamera(double longitude, double latitude, double height, double heading, double tilt);
	void FlyTo(double longitude, double latitude, double height, double heading, double tilt, double seconds, std::function<void()> onArrive = nullptr); // height: 해발(m), tilt: 0 아래 ~ 90 수평
	void FlyAround(double longitude, double latitude, double distance, double heading, double tilt, double seconds, std::function<void()> onArrive = nullptr); // 그 지점을 distance만큼 떨어져서 바라봄
	void SetControl(CameraControl control);
	void Follow(int32_t shapeId, double lookHeight, double distance, double heading, double tilt); // 물체 가운데에서 lookHeight 위를 distance만큼 떨어져 바라보며 따라감. 끌면 둘러보고 휠로 거리 조절. 벽에 가리면 앞으로 당김. SetControl로 끝냄
	float GetGroundHeight(double longitude, double latitude); // 가장 자세한 지형으로 계산한 땅 높이

	// ---- 거리와 방위 (타원체 기준) ----
	static double GetDistance(const glm::dvec2& from, const glm::dvec2& to);                  // 두 경위도 사이의 땅 위 거리(m)
	static double GetAzimuth(const glm::dvec2& from, const glm::dvec2& to);                   // 북쪽이 0, 시계 방향
	static glm::dvec2 MoveTo(const glm::dvec2& from, double azimuth, double distance);     // 그 방위로 distance만큼 간 곳
	static glm::dvec3 GetOffset(const glm::dvec3& from, const glm::dvec3& eastNorthUp);       // 그 자리의 동·북·위로 몇 m 옮긴 곳 (수 km 안에서)
	static std::vector<glm::dvec3> GetPath(const glm::dvec2& from, double azimuth, double distance, double height, int32_t count); // 선을 그릴 점들

	// ---- 올리는 것과 물리 ----
	World::Objects& GetItems();
	World::BuildingStyles& GetStyles();                                  // 건물별 색·숨김. 콘텐츠를 시작할 때는 비어 있고, 끝나면 전 상태로 돌아감
	Physics&        GetPhysics() { return m_physics; }

	// ---- 키보드 ----
	bool IsKeyDown(int32_t key) const { return key >= 0 && key < 256 && m_keys[key]; }
	glm::dvec2 GetMoveInput() const;                                     // WASD나 화살표 키로 가려는 쪽 (오른쪽, 앞). 길이 0 또는 1

	// ---- 왼쪽 패널 ----
	void SetMessage(const std::wstring& text);
	void SetButtons(const std::vector<std::wstring>& names);          // 최대 5개

	// ---- 프로그램이 부르는 부분 ----
	bool Run(size_t index);
	void Stop();                                                      // 콘텐츠가 스스로 끝낼 때도 부름
	bool IsRunning() const { return m_content != nullptr; }
	void Update(double seconds);
	bool OnClick(const World::PickResult& pick);
	void OnButton(int32_t index);
	void OnKey(int32_t key, bool isDown);
	void ReleaseKeys();                                               // 다른 창으로 옮겨 키를 뗀 것을 알 수 없을 때
	std::string TestWalk(double longitude, double latitude, double limit);       // 검사 모드: 따라가는 물체가 그 지점에 닿을 때까지 카메라를 돌리며 W를 누름 (limit: 최대 초)
	std::function<void(const std::wstring&)> m_onMessage;
	std::function<void(const std::vector<std::wstring>&)> m_onButtons;
	std::function<void()> m_onStop;                                     // 콘텐츠가 끝나 설정을 되돌린 뒤

private:
	struct Pose { double longitude, latitude, height, heading, tilt; };
	struct Flight { Pose from, to; double seconds = 0.0, elapsed = 0.0, hop = 0.0; std::function<void()> onArrive; bool isActive = false; };
	struct Following { int32_t shapeId = 0; double lookHeight = 0.0, seenDistance = 0.0, baseHeight = 0.0; bool isFirst = true; };
	void Apply(const Pose& pose);
	void UpdateFollow(double seconds);
	void Call(const std::function<void()>& work);

	WorldMode& m_world;
	std::unique_ptr<Content> m_content;
	int32_t m_callDepth = 0;          // 콘텐츠의 함수가 실행되는 중이면 0보다 큼
	bool    m_isStopRequested = false;
	Physics m_physics;
	Flight  m_flight;
	Following m_following;
	bool    m_keys[256] = {};
	World::WorldSettings m_savedSettings;
	World::BuildingStyles m_savedStyles;
	Pose    m_savedPose{};
};
