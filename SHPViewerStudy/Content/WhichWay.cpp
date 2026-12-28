#include <pch.h>
#include <random>
#include "Content/Content.h"

// 지금 부산은 어느 쪽: 우리나라 어딘가의 하늘에 서서 정해진 도시가 있는 방향을 맞힌다
class WhichWay : public Content
{
	// 문제에 나오는 도시
	struct Place
	{
		const wchar_t* name; // 화면에 쓰는 이름
		double longitude, latitude;
	};
	static constexpr Place kPlaces[] = {
		{ L"부산", 129.0756, 35.1796 }, { L"서울", 126.9780, 37.5665 }, { L"대구",   128.6014, 35.8714 },
		{ L"광주", 126.8526, 35.1595 }, { L"강릉", 128.8761, 37.7519 }, { L"제주",   126.5312, 33.4996 },
		{ L"인천", 126.7052, 37.4563 }, { L"대전", 127.3845, 36.3504 }, { L"울산",   129.3114, 35.5384 },
		{ L"수원", 127.0286, 37.2636 }, { L"춘천", 127.7298, 37.8813 }, { L"전주",   127.1480, 35.8242 },
		{ L"목포", 126.3922, 34.8118 }, { L"여수", 127.6622, 34.7604 }, { L"포항",   129.3435, 36.0190 },
		{ L"안동", 128.7294, 36.5684 }, { L"속초", 128.5918, 38.2070 }, { L"서귀포", 126.5600, 33.2541 },
	};
	static constexpr int32_t kTargets = 7; // 맞힐 목표의 수. 앞의 6개 도시와 "정북쪽"
	static constexpr int32_t kNorth   = 6; // "정북쪽"의 목표 번호
	static constexpr int32_t kRounds  = 5; // 한 판의 문제 수

	std::mt19937 m_random{ std::random_device{}() }; // 문제를 고르는 난수
	int32_t m_target     = 0;     // 맞힐 목표 (kPlaces의 번호 또는 kNorth)
	int32_t m_place      = -1;    // 지금 서 있는 도시 (kPlaces의 번호). -1이면 아직 없음
	int32_t m_round      = 0;     // 지금 몇 번째 문제인지 (1부터)
	double  m_errorSum   = 0.0;   // 이번 판에서 벗어난 각도의 합 (도)
	double  m_answer     = 0.0;   // 맞는 방위 (도)
	bool    m_isAnswered = false; // 이번 문제에 답했는지

	const wchar_t* GetTargetName() const { return m_target == kNorth ? L"정북쪽" : kPlaces[m_target].name; }

	// 새 도시를 골라 그 하늘에 세우고 문제를 냄
	void ShowNextQuestion(ContentHost& host)
	{
		if (m_round >= kRounds) { m_round = 0; m_errorSum = 0.0; }
		m_round++;
		m_isAnswered = false;

		// 바로 앞 문제와 다르고 목표에서 40km 넘게 떨어진 도시를 고름
		glm::dvec2 target(kPlaces[m_target % kNorth].longitude, kPlaces[m_target % kNorth].latitude);
		int32_t place = m_place;
		while (place == m_place ||
			(m_target != kNorth && ContentHost::GetDistance({ kPlaces[place].longitude, kPlaces[place].latitude }, target) < 40000.0)) {
			place = std::uniform_int_distribution<int32_t>(0, static_cast<int32_t>(std::size(kPlaces)) - 1)(m_random);
		}
		m_place = place;
		const Place& here = kPlaces[m_place];
		m_answer = m_target == kNorth ? 0.0 : ContentHost::GetAzimuth({ here.longitude, here.latitude }, target);

		// 땅에서 250m 위에 아무 방향이나 보고 섬
		host.GetItems().Clear();
		host.SetControl(CameraControl::LookAround);
		host.SetCamera(here.longitude, here.latitude, host.GetGroundHeight(here.longitude, here.latitude) + 250.0,
			std::uniform_real_distribution<double>(0.0, 360.0)(m_random), 78.0);

		// 화면 위쪽의 문제와 가운데 십자
		World::Label title;
		title.text       = GetTitle();
		title.isOnScreen = true;
		title.lonLat     = { 0.0, 0.9, 0.0 };
		title.size       = 34.0f;
		title.anchor     = { 0.5f, 1.0f };
		host.GetItems().Add(title);
		World::Label aim;
		aim.text       = L"┼";
		aim.isOnScreen = true;
		aim.size       = 40.0f;
		aim.anchor     = { 0.5f, 0.5f };
		aim.color      = { 1.0f, 0.85f, 0.2f, 1.0f };
		host.GetItems().Add(aim);

		host.SetButtons({ L"이 방향이다", L"다른 도시로" });
		host.SetMessage(std::to_wstring(m_round) + L" / " + std::to_wstring(kRounds) +
			L" 문제\n\n끌어서 제자리에서 둘러보고, 맞다고 생각하는 방향을 화면 가운데 십자에 맞춘 뒤 \"이 방향이다\"를 누르세요.");
	}

	// 화면 위쪽에 쓰는 문제
	std::wstring GetTitle() const
	{
		if (m_target == kNorth) return L"정북쪽은 어느 쪽?";
		std::wstring name = GetTargetName();
		bool hasFinal = (name.back() - 0xAC00) % 28 != 0; // 받침이 있으면 "은", 없으면 "는"
		return L"지금 " + name + (hasFinal ? L"은" : L"는") + L" 어느 쪽?";
	}

	// 화면 가운데가 가리키는 방위를 답으로 받아 맞는 방향과 함께 보여 줌
	void Answer(ContentHost& host)
	{
		// 벗어난 각도
		const Place& here = kPlaces[m_place];
		const glm::dvec2 from(here.longitude, here.latitude);
		const double guess    = host.GetScene().GetCamera().m_heading;             // 고른 방위 (도)
		const double error    = std::abs(std::remainder(guess - m_answer, 360.0)); // 벗어난 각도 (0~180도)
		const double distance = m_target == kNorth ? 200000.0                      // 선의 길이 (m). 정북쪽은 200km
			: ContentHost::GetDistance(from, { kPlaces[m_target].longitude, kPlaces[m_target].latitude });
		m_errorSum += error;
		m_isAnswered = true;

		// 고른 방향과 맞는 방향의 선과 이름
		host.GetItems().Clear();
		auto addLine = [&](double azimuth, const glm::vec4& color, const std::wstring& name) {
			World::Line line;
			line.points          = ContentHost::GetPath(from, azimuth, distance, 300.0, 64);
			line.color           = color;
			line.width           = 6.0f;
			line.isAlwaysVisible = true;
			host.GetItems().Add(line);
			glm::dvec2 end(line.points.back());
			World::Label label;
			label.text   = name;
			label.lonLat = { end, 3000.0 };
			label.color  = color;
			label.size   = 24.0f;
			label.anchor = { 0.5f, -0.3f };
			host.GetItems().Add(label);
		};
		addLine(guess, { 1.0f, 0.82f, 0.2f, 1.0f }, L"내가 고른 방향");
		addLine(m_answer, { 0.35f, 0.95f, 0.45f, 1.0f }, m_target == kNorth ? L"정북쪽" : kPlaces[m_target].name);

		// 서 있던 곳의 이름과 화면 위쪽의 결과
		World::Label start;
		start.text   = std::wstring(L"여기는 ") + here.name;
		start.lonLat = { from, 3000.0 };
		start.size   = 26.0f;
		start.anchor = { 0.5f, 1.2f };
		host.GetItems().Add(start);
		wchar_t text[128];
		swprintf_s(text, L"%.0f도 벗어남", error);
		World::Label result;
		result.text       = text;
		result.isOnScreen = true;
		result.lonLat     = { 0.0, 0.9, 0.0 };
		result.size       = 34.0f;
		result.anchor     = { 0.5f, 1.0f };
		host.GetItems().Add(result);

		// 두 선이 모두 보이는 높이로 올라감
		glm::dvec2 guessEnd  = ContentHost::GetMovedLonLat(from, guess, distance);
		glm::dvec2 answerEnd = ContentHost::GetMovedLonLat(from, m_answer, distance);
		glm::dvec2 southWest = glm::min(from, glm::min(guessEnd, answerEnd));
		glm::dvec2 northEast = glm::max(from, glm::max(guessEnd, answerEnd));
		glm::dvec2 middle    = (southWest + northEast) * 0.5;
		double extent = (std::max)((northEast.x - southWest.x) * 90000.0 / host.GetScene().GetCamera().m_aspect,
			(northEast.y - southWest.y) * 111000.0); // 화면 세로로 담을 길이 (m). 1도를 동서 90km, 남북 111km로 어림
		host.SetControl(CameraControl::Free);
		host.FlyTo(middle.x, middle.y, (std::max)(extent * 1.75, 60000.0), 0.0, 0.0, 3.0);

		// 왼쪽 패널의 결과
		std::wstring message = std::to_wstring(m_round) + L" / " + std::to_wstring(kRounds) + L" 문제\n\n여기는 " + here.name + L"\n";
		if (m_target != kNorth) {
			swprintf_s(text, L"%s까지 %.0f km\n", GetTargetName(), distance / 1000.0);
			message += text;
		}
		swprintf_s(text, L"맞는 방위 %.0f도, 고른 방위 %.0f도\n%.0f도 벗어남\n\n평균 %.0f도 벗어남",
			m_answer, std::fmod(guess + 3600.0, 360.0), error, m_errorSum / m_round);
		host.SetMessage(message + text);
		host.SetButtons({ m_round >= kRounds ? L"처음부터 다시" : L"다음 문제", L"다른 도시로" });
	}

public:
	// 지도를 문제에 맞게 바꾸고 첫 문제를 냄
	void Start(ContentHost& host) override
	{
		World::WorldSettings& settings = host.GetSettings();
		settings.layers.ShowOnlyImages({ "world.photo", "vworld.satellite" }); // 지명이 보이지 않는 지도
		settings.hour = 12.0;                            // 그림자 방향으로 너무 쉽게 알 수 없는 시각
		settings.isShowSky = settings.isShowShadow = host.GetOption("sun") == 0;
		ShowNextQuestion(host);
	}

	// 단추: 0 답하기 또는 다음 문제, 1 맞힐 도시 바꾸기
	void OnButton(ContentHost& host, int32_t index) override
	{
		if (index == 1) {
			m_target   = (m_target + 1) % kTargets;
			m_round    = 0;
			m_errorSum = 0.0;
			ShowNextQuestion(host);
		}
		else if (m_isAnswered) ShowNextQuestion(host);
		else Answer(host);
	}

	bool OnClick(ContentHost&, const World::PickResult&) override { return true; } // 건물 정보 창을 열지 않음
};

static RegisterContent s_register("which-way", L"지금 부산은 어느 쪽", L"낯선 곳의 하늘에서 부산이 있는 방향을 맞힙니다.",
	[] { return std::make_unique<WhichWay>(); },
	{ { "sun", L"해와 그림자", { L"보임", L"숨김 (더 어려움)" } } });
