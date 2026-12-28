#include <pch.h>
#include "Content/Content.h"

// 산에서 공 굴리기: 누른 자리에 공을 떨어뜨려 실제 지형을 따라 어디까지 굴러가는지 본다. 공을 끌었다 놓으면 새총처럼 쏜다
// 물리, 화면에 붙인 단추와 막대, 마우스로 물체를 잡는 본보기
class RollingBall : public Content
{
	// 떨어뜨린 공 하나
	struct Ball
	{
		int32_t    shape = 0;        // 공의 물체 번호
		int32_t    trail = 0;        // 지나간 자리를 그리는 선의 번호. 0이면 그리지 않음
		glm::dvec3 start{ 0.0 };     // 떨어뜨린 곳 (경도, 위도, 해발)
		glm::dvec3 last{ 0.0 };      // 마지막으로 거리를 잰 곳
		double     length    = 0.0;  // 굴러간 거리 (m)
		double     maxSpeed  = 0.0;  // 가장 빠른 속도 (m/s)
		bool       isRolling = true; // 굴러가는 중인지
	};
	static constexpr double kLongitude = 126.9780, kLatitude = 37.6586; // 북한산 백운대
	static constexpr double kGround    = 3500.0;                        // 땅을 넣는 둘레 (m)
	static constexpr size_t kMaxBalls  = 1000;                          // 떨어뜨릴 수 있는 공의 수

	static constexpr double kMaxSpeed  = 60.0;                          // 끝까지 끌었을 때 쏘는 속도 (m/s)

	std::vector<Ball> m_balls;                        // 떨어뜨린 순서
	PhysicsQuality m_quality = PhysicsQuality::Game;  // 단추로 바꾸는 계산 정밀도
	double m_messageAfter    = 0.0;                   // 글을 다시 쓸 때까지 남은 시간 (초)
	int32_t   m_dropButton = 0;                       // 화면 단추: 꼭대기에서 굴리기
	int32_t   m_powerPanel = 0;                       // 화면 막대: 쏘는 세기
	int32_t   m_aimedBall  = 0;                       // 끌고 있는 공의 물체 번호. 0이면 없음
	int32_t   m_aimLine    = 0;                       // 쏠 방향을 그리는 선의 번호
	glm::vec2 m_aimStart{ 0.0f };                     // 공을 잡은 화면 위치 (-1 ~ 1)
	glm::vec3 m_aimVelocity{ 0.0f };                  // 놓으면 주는 속도 (동, 북, 위) m/s

	// 화면 아래에 단추와 세기 막대를 붙임
	void AddPanels(ContentHost& host)
	{
		World::Panel button;
		button.position = { 0.0f, -1.0f };
		button.offset   = { 0.0f, 24.0f };
		button.anchor   = { 0.5f, 0.0f };
		button.size     = { 220.0f, 52.0f };
		button.color    = { 0.12f, 0.36f, 0.62f, 0.92f };
		button.text     = L"꼭대기에서 굴리기";
		button.isButton = true;
		m_dropButton = host.GetItems().Add(button);

		World::Panel power;
		power.position  = { 0.0f, -1.0f };
		power.offset    = { 0.0f, 92.0f };
		power.anchor    = { 0.5f, 0.0f };
		power.size      = { 320.0f, 34.0f };
		power.barColor  = { 0.95f, 0.45f, 0.15f, 0.95f };
		power.textSize  = 16.0f;
		power.isVisible = false;
		m_powerPanel = host.GetItems().Add(power);
	}

	// 끈 쪽의 반대로 쏠 속도를 정하고 선과 막대로 보임
	void Aim(ContentHost& host, const glm::vec2& position)
	{
		const World::Shape* shape = host.GetItems().GetShape(m_aimedBall);
		if (!shape) return;
		const glm::dvec3 ball = shape->lonLat;
		const World::WorldCamera& camera = host.GetScene().GetCamera();
		const glm::vec2 pulled = (position - m_aimStart) * glm::vec2(camera.m_aspect, 1.0f);   // 가로와 세로의 1이 같은 길이가 되게 맞춤
		const float power      = glm::clamp(glm::length(pulled) / 0.6f, 0.0f, 1.0f);           // 화면 높이의 30%를 끌면 가장 셈
		const double heading   = camera.m_heading * Geo::kDegToRad + std::atan2(-pulled.x, -pulled.y); // 화면 위쪽이 카메라가 보는 방위
		m_aimVelocity = glm::vec3(glm::dvec3(std::sin(heading) * 0.9, std::cos(heading) * 0.9, 0.44) * (power * kMaxSpeed)); // 26도 위로
		if (World::Line* line = host.GetItems().GetLine(m_aimLine)) line->points = { ball, ContentHost::GetOffset(ball, glm::dvec3(m_aimVelocity) * 3.0) };
		if (World::Panel* panel = host.GetItems().GetPanel(m_powerPanel)) {
			panel->isVisible = true;
			panel->bar       = power;
			panel->text      = L"세기 " + std::to_wstring(static_cast<int32_t>(power * kMaxSpeed * 3.6)) + L" km/h";
		}
	}

	// 조준을 끝냄
	void EndAim(ContentHost& host)
	{
		host.GetItems().Remove(m_aimLine);
		if (World::Panel* panel = host.GetItems().GetPanel(m_powerPanel)) panel->isVisible = false;
		m_aimedBall = m_aimLine = 0;
	}

	// 공을 모두 치우고 물리 계산을 처음부터 시작
	void StartPhysics(ContentHost& host)
	{
		host.GetItems().Clear();
		m_balls.clear();
		host.GetPhysics().Start(host.GetScene(), kLongitude, kLatitude, m_quality);
		host.GetPhysics().AddGround(kLongitude, kLatitude, kGround);
		host.SetButtons({ L"꼭대기에서 굴리기", L"공 100개", m_quality == PhysicsQuality::Game ? L"정밀 계산으로" : L"빠른 계산으로" });
		host.SetMessage(L"지도를 누르면 그 자리에 지름 6m 공을 떨어뜨립니다.\n공을 끌었다 놓으면 반대쪽으로 쏩니다.");
		m_aimedBall = m_aimLine = 0;
		AddPanels(host);
	}

	// 땅(height) 위 13m에서 공을 떨어뜨림
	void Drop(ContentHost& host, double longitude, double latitude, double height, bool hasTrail)
	{
		if (m_balls.size() >= kMaxBalls) return;

		// 보이는 공
		Ball ball;
		World::Shape shape;
		shape.kind   = World::ShapeKind::Sphere;
		shape.size   = glm::vec3(6.0f);
		shape.lonLat = { longitude, latitude, height + 13.0 };
		shape.color  = m_balls.size() % 2 ? glm::vec4(0.95f, 0.45f, 0.15f, 1.0f) : glm::vec4(0.95f, 0.80f, 0.15f, 1.0f);
		ball.shape = host.GetItems().Add(shape);

		// 물리 계산에 넣음
		BodyInfo info;
		info.mass   = 5000.0f;
		info.bounce = 0.35f;
		host.GetPhysics().AddBody(ball.shape, shape, info);

		// 지나간 자리를 그리는 선
		if (hasTrail) {
			World::Line trail;
			trail.isOnGround = false;
			trail.color      = shape.color;
			trail.width      = 3.0f;
			trail.points.push_back(shape.lonLat);
			ball.trail = host.GetItems().Add(trail);
		}
		ball.start = ball.last = shape.lonLat;
		m_balls.push_back(ball);
	}

public:
	// 백운대를 위성 사진으로 비추고 물리 계산을 시작
	void Start(ContentHost& host) override
	{
		host.GetSettings().layers.ShowOnlyImages({ "world.photo", "vworld.satellite" });
		host.GetSettings().isShowRelief = true; // 평평한 땅에서는 공이 구르지 않음
		m_quality = host.GetOption("quality") == 1 ? PhysicsQuality::Precise : PhysicsQuality::Game;
		host.SetArea(kLongitude - 0.12, kLatitude - 0.10, kLongitude + 0.12, kLatitude + 0.10); // 산 둘레만 읽음
		host.FlyAround(kLongitude, kLatitude, 1300.0, 200.0, 62.0, 2.0);
		StartPhysics(host);
	}

	// 공을 잡아 끌면 조준하고 놓으면 쏨. 공이 아닌 곳은 카메라가 움직이게 둠
	bool OnMouse(ContentHost& host, const MouseEvent& mouse) override
	{
		if (mouse.action == MouseAction::Down && mouse.isLeft) {
			const int32_t shape = host.PickShape(mouse.position);
			if (!shape) return false;
			World::Line line;
			line.isOnGround      = false;
			line.isAlwaysVisible = true;
			line.color           = { 1.0f, 0.85f, 0.2f, 1.0f };
			m_aimedBall = shape;
			m_aimLine   = host.GetItems().Add(line);
			m_aimStart  = mouse.position;
			Aim(host, mouse.position);
			return true;
		}
		if (!m_aimedBall) return false;
		if (mouse.action == MouseAction::Move) Aim(host, mouse.position);
		if (mouse.action == MouseAction::Up && mouse.isLeft) {
			host.GetPhysics().Push(m_aimedBall, m_aimVelocity);
			EndAim(host);
		}
		if (mouse.action == MouseAction::Cancel) EndAim(host); // 놓친 것이므로 쏘지 않음
		return mouse.action != MouseAction::Wheel;
	}

	void OnPanel(ContentHost& host, int32_t id) override { if (id == m_dropButton) OnButton(host, 0); }

	// 백운대에서 2300m 안을 누르면 그 자리에 공을 떨어뜨림
	bool OnClick(ContentHost& host, const World::PickResult& pick) override
	{
		if (pick.isHit && ContentHost::GetDistance({ kLongitude, kLatitude }, glm::dvec2(pick.lonLat)) < 2300.0)
			Drop(host, pick.lonLat.x, pick.lonLat.y, pick.lonLat.z, true);
		return true;
	}

	// 단추: 0 꼭대기에서 굴리기, 1 공 100개, 2 계산 정밀도 바꾸기
	void OnButton(ContentHost& host, int32_t index) override
	{
		if (index == 0) Drop(host, kLongitude, kLatitude, host.GetGroundHeight(kLongitude, kLatitude), true);
		if (index == 1) {
			for (int32_t i = 0; i < 100; i++) {
				glm::dvec2 place = ContentHost::GetMovedLonLat({ kLongitude, kLatitude }, i * 137.5, 12.0 * std::sqrt(i + 0.5)); // 해바라기 씨처럼 고르게
				Drop(host, place.x, place.y, host.GetGroundHeight(place.x, place.y), false);
			}
		}
		if (index == 2) {
			m_quality = m_quality == PhysicsQuality::Game ? PhysicsQuality::Precise : PhysicsQuality::Game;
			StartPhysics(host);
		}
	}

	// 공마다 거리와 속도를 재고, 마지막 공의 기록을 0.3초마다 보여 줌
	void Update(ContentHost& host, double seconds) override
	{
		if (m_aimedBall) Aim(host, host.GetMousePosition()); // 굴러가는 공이면 선이 따라감
		for (Ball& ball : m_balls) {
			ball.isRolling = host.GetPhysics().IsMoving(ball.shape); // 멈춘 공도 다른 공에 맞으면 다시 구름
			World::Shape* shape = ball.isRolling ? host.GetItems().GetShape(ball.shape) : nullptr;
			if (!shape) continue;

			glm::dvec3 place = shape->lonLat;
			double movedDistance = ContentHost::GetDistance(glm::dvec2(ball.last), glm::dvec2(place));
			ball.maxSpeed = (std::max)(ball.maxSpeed, static_cast<double>(glm::length(host.GetPhysics().GetVelocity(ball.shape))));

			// 4m 넘게 갈 때마다 거리와 선을 늘림
			if (movedDistance > 4.0) {
				ball.length += movedDistance;
				ball.last = place;
				if (World::Line* trail = host.GetItems().GetLine(ball.trail)) trail->points.push_back(place);
			}

			// 땅이 끝나는 곳에서 멈춤
			if (ContentHost::GetDistance({ kLongitude, kLatitude }, glm::dvec2(place)) > kGround - 50.0) {
				host.GetPhysics().Remove(ball.shape);
				ball.isRolling = false;
			}
		}

		// 마지막 공의 기록
		m_messageAfter -= seconds;
		if (m_balls.empty() || m_messageAfter > 0.0) return;
		m_messageAfter = 0.3;
		const Ball& ball = m_balls.back();
		wchar_t text[256];
		swprintf_s(text, L"공 %zu개\n\n마지막 공\n굴러간 거리 %.0f m\n내려간 높이 %.0f m\n가장 빠른 속도 %.0f km/h\n%s\n\n물리 계산 %.2f ms",
			m_balls.size(), ball.length, ball.start.z - ball.last.z, ball.maxSpeed * 3.6,
			ball.isRolling ? L"굴러가는 중" : L"멈춤", host.GetPhysics().m_lastMilliseconds);
		host.SetMessage(text);
	}
};

static RegisterContent s_register("rolling-ball", L"산에서 공 굴리기", L"북한산 꼭대기에서 공을 굴려 실제 지형을 따라 어디까지 가는지 봅니다.",
	[] { return std::make_unique<RollingBall>(); },
	{ { "quality", L"계산", { L"빠르게", L"정밀하게" } } });
