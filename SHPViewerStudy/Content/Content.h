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
	virtual void OnButton(ContentHost& host, int32_t index) {}                               // SetButtons로 만든 단추를 눌렀을 때
	virtual void Stop(ContentHost& host) {}                                                  // 끝낼 때. 물체·물리·카메라 설정은 host가 되돌림
};

struct ContentInfo {
	std::wstring name, description;
	std::function<std::unique_ptr<Content>()> make;
};
std::vector<ContentInfo>& ContentList(); // 등록된 콘텐츠 (이름 순)

struct RegisterContent {
	RegisterContent(const wchar_t* name, const wchar_t* description, std::function<std::unique_ptr<Content>()> make);
};

enum class CameraControl { Free, LookAround, Locked }; // 자유, 제자리에서 둘러보기만, 조작 막음

// 콘텐츠가 엔진을 쓰는 창구
class ContentHost
{
public:
	explicit ContentHost(WorldMode& world) : m_world(world) {}

	// ---- 지도와 카메라 ----
	World::WorldScene&    Scene();
	World::WorldSettings& Settings();                                 // 지도 종류, 시각, 그릴 범위 등. 바꾼 뒤 Scene().ApplySettings()
	void SetArea(double west, double south, double east, double north, int32_t maxZoom = 19); // 필요한 타일만 읽도록 범위와 가장 자세한 줌을 정함
	void SetCamera(double lon, double lat, double height, double heading, double tilt);
	void FlyTo(double lon, double lat, double height, double heading, double tilt, double seconds, std::function<void()> onArrive = nullptr); // height: 해발(m), tilt: 0 아래 ~ 90 수평
	void FlyAround(double lon, double lat, double distance, double heading, double tilt, double seconds, std::function<void()> onArrive = nullptr); // 그 지점을 distance만큼 떨어져서 바라봄
	void SetControl(CameraControl control);
	float GroundHeight(double lon, double lat); // 가장 자세한 지형으로 계산한 땅 높이

	// ---- 거리와 방위 (타원체 기준) ----
	static double Distance(const glm::dvec2& from, const glm::dvec2& to);                  // 두 경위도 사이의 땅 위 거리(m)
	static double Azimuth(const glm::dvec2& from, const glm::dvec2& to);                   // 북쪽이 0, 시계 방향
	static glm::dvec2 MoveTo(const glm::dvec2& from, double azimuth, double distance);     // 그 방위로 distance만큼 간 곳
	static std::vector<glm::dvec3> Path(const glm::dvec2& from, double azimuth, double distance, double height, int32_t count); // 선을 그릴 점들

	// ---- 올리는 것과 물리 ----
	World::Objects& Items();
	World::BuildingStyles& Styles();                                  // 건물별 색·숨김. 콘텐츠를 시작할 때는 비어 있고, 끝나면 전 상태로 돌아감
	Physics&        GetPhysics() { return m_physics; }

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
	std::function<void(const std::wstring&)> onMessage;
	std::function<void(const std::vector<std::wstring>&)> onButtons;
	std::function<void()> onStop;                                     // 콘텐츠가 끝나 설정을 되돌린 뒤

private:
	struct Pose { double lon, lat, height, heading, tilt; };
	struct Flight { Pose from, to; double seconds = 0.0, elapsed = 0.0, hop = 0.0; std::function<void()> onArrive; bool isActive = false; };
	void Apply(const Pose& pose);
	void Call(const std::function<void()>& work);

	WorldMode& m_world;
	std::unique_ptr<Content> m_content;
	int32_t m_callDepth = 0;          // 콘텐츠의 함수가 실행되는 중이면 0보다 큼
	bool    m_isStopRequested = false;
	Physics m_physics;
	Flight  m_flight;
	World::WorldSettings m_savedSettings;
	World::BuildingStyles m_savedStyles;
	Pose    m_savedPose{};
};
