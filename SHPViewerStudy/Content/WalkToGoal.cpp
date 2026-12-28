#include <pch.h>
#include "Content/Walker.h"

// 걸어서 찾아가기: 해운대역 앞에서 바닷가까지 걸어간다. 키보드, 캐릭터, 감지 영역, 충돌 알림을 쓰는 본보기
class WalkToGoal : public Content
{
	// 찾아갈 곳
	struct Goal
	{
		const wchar_t* name; // 표지판과 안내 글에 쓰는 이름
		double longitude, latitude;
	};
	static constexpr double kLongitude = 129.15946, kLatitude = 35.16305; // 해운대역 앞 구남로 들머리
	static constexpr Goal   kGoals[]   = { { L"해운대해수욕장", 129.16034, 35.15872 }, { L"동백섬 들머리", 129.15301, 35.15717 } };
	static constexpr double kReach     = 8.0; // 목표의 반지름 (m)

	Walker  m_walker;                          // 키보드로 움직이는 사람
	size_t  m_goal   = 0;                      // 지금 목표 (kGoals의 번호)
	int32_t m_sensor = 0;                      // 목표에 놓은 감지 영역의 물체 번호
	int32_t m_sign   = 0;                      // 목표 위에 띄운 글자의 번호
	std::vector<int32_t> m_balls;              // 차고 놀 공들의 물체 번호
	double  m_seconds        = 0.0;            // 처음 움직인 뒤 지난 시간 (초)
	double  m_walkedDistance = 0.0;            // 걸은 거리 (m)
	double  m_messageAfter   = 0.0;            // 글을 다시 쓸 때까지 남은 시간 (초)
	double  m_bestSeconds[std::size(kGoals)] = {}; // 목표마다 가장 빠른 기록 (초). 0이면 기록 없음
	int32_t m_kickCount = 0;                   // 공을 찬 횟수
	bool    m_isArrived = false;               // 목표에 닿았는지
	bool    m_isStarted = false;               // 처음 움직였는지. 이때부터 시간을 잼
	glm::dvec2 m_lastPlace{ 0.0 };             // 마지막으로 거리를 잰 곳 (경도, 위도)

	// 기록을 지우고 출발점에서 다시 시작
	void Begin(ContentHost& host)
	{
		host.GetItems().Clear();
		m_balls.clear();
		m_seconds = m_walkedDistance = m_messageAfter = 0.0;
		m_kickCount = 0;
		m_isArrived = m_isStarted = false;

		// 목표 쪽을 보고 선 사람
		const Goal& goal = kGoals[m_goal];
		Physics& physics = host.GetPhysics();
		physics.Start(host.GetScene(), kLongitude, kLatitude, PhysicsQuality::Game, true);
		m_walker = Walker();
		m_walker.Start(host, kLongitude, kLatitude, ContentHost::GetAzimuth({ kLongitude, kLatitude }, { goal.longitude, goal.latitude }));
		m_lastPlace = { kLongitude, kLatitude };

		// 목표: 보이는 기둥과, 들어오면 알려 주는 감지 영역
		const double ground = host.GetGroundHeight(goal.longitude, goal.latitude);
		World::Line ring; // 땅을 따라 그려서 비탈에서도 묻히지 않음
		ring.width = 6.0f;
		ring.color = { 0.98f, 0.62f, 0.10f, 1.0f };
		for (int32_t i = 0; i <= 48; i++)
			ring.points.push_back(glm::dvec3(ContentHost::GetMovedLonLat({ goal.longitude, goal.latitude }, i * 7.5, kReach), 0.0));
		host.GetItems().Add(ring);

		World::Line beam; // 멀리서도 보이는 90m 기둥
		beam.isOnGround      = false;
		beam.isAlwaysVisible = true;
		beam.width           = 5.0f;
		beam.color           = { 1.0f, 0.65f, 0.1f, 0.85f };
		beam.points          = { { goal.longitude, goal.latitude, ground }, { goal.longitude, goal.latitude, ground + 90.0 } };
		host.GetItems().Add(beam);

		World::Label sign; // 기둥 위의 이름
		sign.text   = goal.name;
		sign.lonLat = { goal.longitude, goal.latitude, ground + 92.0 };
		sign.size   = 24.0f;
		sign.color  = { 1.0f, 0.9f, 0.7f, 1.0f };
		m_sign = host.GetItems().Add(sign);

		World::Shape area; // 보이지 않는 감지 영역
		area.kind      = World::ShapeKind::Cylinder;
		area.size      = glm::vec3(kReach * 2.0, kReach * 2.0, 10.0f); // 비탈이라 위아래로 넉넉하게
		area.lonLat    = { goal.longitude, goal.latitude, ground };
		area.isVisible = false;
		m_sensor = host.GetItems().Add(area);
		BodyInfo sensor;
		sensor.isSensor = true;
		physics.AddBody(m_sensor, area, sensor);

		// 출발점 앞에 차고 놀 공
		const double azimuth = ContentHost::GetAzimuth({ kLongitude, kLatitude }, { goal.longitude, goal.latitude });
		for (int32_t i = 0; i < 5; i++) {
			glm::dvec2 place = ContentHost::GetMovedLonLat(ContentHost::GetMovedLonLat({ kLongitude, kLatitude }, azimuth, 6.0 + i), azimuth + 90.0, (i - 2) * 1.6);
			World::Shape ball;
			ball.kind   = World::ShapeKind::Sphere;
			ball.size   = glm::vec3(0.8f);
			ball.lonLat = { place, host.GetGroundHeight(place.x, place.y) + 0.6 };
			ball.color  = { 0.95f, 0.35f, 0.25f, 1.0f };
			BodyInfo body;
			body.mass           = 4.0f;
			body.bounce         = 0.6f;
			body.linearDamping  = 0.15f;
			body.angularDamping = 0.4f;
			m_balls.push_back(host.GetItems().Add(ball));
			physics.AddBody(m_balls.back(), ball, body);
		}
		ShowMessage(host);
	}

	// 왼쪽 패널에 남은 거리와 기록을 씀
	void ShowMessage(ContentHost& host)
	{
		const Goal& goal = kGoals[m_goal];
		wchar_t text[400];
		if (m_isArrived) {
			swprintf_s(text, L"도착!\n\n걸린 시간 %.1f초\n걸은 거리 %.0f m\n공을 찬 횟수 %d\n가장 빠른 기록 %.1f초",
				m_seconds, m_walkedDistance, m_kickCount, m_bestSeconds[m_goal]);
		}
		else {
			swprintf_s(text, L"%s까지 %.0f m\n시간 %.0f초, 걸은 거리 %.0f m\n공을 찬 횟수 %d\n\n"
				L"W A S D 걷기\nShift 달리기, 스페이스 뛰기\n끌기·Q E 둘러보기, 휠 거리",
				goal.name, ContentHost::GetDistance(m_lastPlace, { goal.longitude, goal.latitude }), m_seconds, m_walkedDistance, m_kickCount);
		}
		host.SetMessage(text);
	}

public:
	// 해운대 둘레만 읽고 출발점에 세움
	void Start(ContentHost& host) override
	{
		host.SetArea(kLongitude - 0.05, kLatitude - 0.05, kLongitude + 0.05, kLatitude + 0.05);
		host.GetSettings().isShowRelief = host.GetOption("ground") == 0; // 물리를 시작하기 전에 정함
		host.SetButtons({ L"처음부터", L"다른 목표" });
		m_goal = host.GetOption("goal");
		Begin(host);
	}

	// 단추: 0 처음부터, 1 다른 목표
	void OnButton(ContentHost& host, int32_t index) override
	{
		if (index == 1) m_goal = (m_goal + 1) % std::size(kGoals);
		Begin(host);
	}

	// 사람이 공에 닿으면 찬 횟수를 세고, 감지 영역에 들어오면 도착
	void OnContact(ContentHost& host, const ContactEvent& contact) override
	{
		if (!contact.isBegin || !contact.Has(m_walker.GetId())) return;
		const int32_t otherId = contact.GetOther(m_walker.GetId());
		if (std::find(m_balls.begin(), m_balls.end(), otherId) != m_balls.end()) m_kickCount++;
		if (otherId != m_sensor || m_isArrived) return;

		// 도착: 기록을 남기고 팔을 흔듦
		m_isArrived = true;
		m_bestSeconds[m_goal] = m_bestSeconds[m_goal] > 0.0 ? (std::min)(m_bestSeconds[m_goal], m_seconds) : m_seconds;
		m_walker.m_canMove = false;
		m_walker.Wave(4.0);
		if (World::Label* sign = host.GetItems().GetLabel(m_sign)) sign->text = L"도착!";
		ShowMessage(host);
	}

	// 사람을 움직이고 시간과 거리를 잼. 글은 0.2초마다 다시 씀
	void Update(ContentHost& host, double seconds) override
	{
		m_walker.Update(host, seconds);
		const glm::dvec2 place(m_walker.GetState().feet);
		const double movedDistance = ContentHost::GetDistance(m_lastPlace, place);
		if (m_isArrived) return;

		m_isStarted = m_isStarted || host.GetMoveInput() != glm::dvec2(0.0); // 처음 움직일 때부터 잼
		if (m_isStarted) m_seconds += seconds;
		if (movedDistance > 0.5) { m_walkedDistance += movedDistance; m_lastPlace = place; }

		m_messageAfter -= seconds;
		if (m_messageAfter > 0.0) return;
		m_messageAfter = 0.2;
		ShowMessage(host);
	}
};

static RegisterContent s_register("walk-to-goal", L"걸어서 찾아가기", L"해운대역 앞에서 목표까지 걸어갑니다. W A S D로 걷고 Shift로 달립니다.",
	[] { return std::make_unique<WalkToGoal>(); },
	{ { "goal", L"목표", { L"해운대해수욕장", L"동백섬 들머리" } }, { "ground", L"땅", { L"실제 높낮이", L"평평하게" } } });
