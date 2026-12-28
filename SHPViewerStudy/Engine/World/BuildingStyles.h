#pragma once
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/type_precision.hpp>
#include "World/TileFormat.h"

namespace World
{
	// 원본 DBF에서 읽은 건물 속성 중 색칠에 쓰는 것. 0은 자료 없음
	struct BuildingFacts
	{
		uint16_t year      = 0; // 사용승인 연도
		uint16_t floors    = 0; // 지상 층수
		uint8_t  structure = 0; // 구조 코드 두 자리
		float    totalArea = 0; // 연면적(m2)
	};

	enum class BuildingField { None, Height, Usage, Year, Floors, Structure, TotalArea }; // 색칠할 속성. Year부터는 원본 DBF를 읽어야 함

	// 건물마다 색을 입히거나 숨긴다. 속성으로 나눈 등급의 색과 건물 하나하나에 정한 색을 함께 다루며, 하나하나 정한 것이 앞선다
	class BuildingStyles
	{
	public:
		struct Class
		{
			std::wstring name;    // 범례에 적을 글
			glm::u8vec3  color;
			bool isShown = true;  // false면 이 등급의 건물을 숨김
		};

		// ---- 속성으로 색칠하고 거르기 ----
		void SetField(BuildingField field); // 색칠할 속성을 바꾸고 등급을 새로 만듦
		BuildingField GetField() const { return m_field; }
		const std::vector<Class>& GetClasses() const { return m_classes; } // 범례. 높이로 칠할 때 마지막은 "추정한 높이"
		void ShowClass(size_t index, bool isShown);
		bool NeedFacts() const { return m_field >= BuildingField::Year; } // 원본 DBF의 속성이 있어야 칠할 수 있는지

		// ---- 건물 하나씩 ----
		// 넓은 타일과 자세한 타일에서 같은 건물은 같은 번호
		static uint64_t GetBuildingId(const BuildingRecord& record) { return static_cast<uint64_t>(record.sourceId) << 32 | record.recordId; }
		// 하나씩 숨긴 건물은 물리 계산에서도 부딪히지 않음
		void SetColor(uint64_t building, const glm::u8vec3& color) { Set(building, glm::u8vec4(color, kSolid)); }
		void Hide(uint64_t building)  { Set(building, glm::u8vec4(0, 0, 0, kHidden)); }
		void Reset(uint64_t building) { if (m_hidden.erase(building)) m_hiddenRevision++; m_single.erase(building); m_revision++; }
		void ResetAll()               { ShowHidden(); m_single.clear(); }
		// 등급이 아니라 하나만 골라 숨겼는지
		bool IsHiddenAlone(const BuildingRecord& record) const
		{
			return m_hidden.count(GetBuildingId(record)) > 0;
		}
		// 하나씩 숨긴 건물을 모두 다시 보이게
		void ShowHidden()
		{
			for (uint64_t building : m_hidden) m_single.erase(building);
			m_hidden.clear();
			m_hiddenRevision++;
			m_revision++;
		}

		const std::unordered_set<uint64_t>& GetHidden() const { return m_hidden; } // 하나씩 숨긴 건물들
		uint32_t GetHiddenRevision() const { return m_hiddenRevision; }            // 하나씩 숨긴 건물이 바뀔 때마다 커짐

		// 전에 복사해 둔 상태로. 번호는 되돌리지 않아야 바뀐 것을 알 수 있음
		void Restore(const BuildingStyles& saved)
		{
			const uint32_t nextRevision       = m_revision + 1;
			const uint32_t nextHiddenRevision = m_hiddenRevision + 1;
			*this = saved;
			m_revision       = nextRevision;
			m_hiddenRevision = nextHiddenRevision;
		}

		// ---- 그리는 쪽에서 사용 ----
		static constexpr uint8_t kDefault = 0, kHidden = 1, kHatched = 128, kSolid = 255; // 색의 네 번째 값: 원래 모습, 숨김, 빗금, 한 가지 색
		bool IsDefault() const { return m_field == BuildingField::None && m_single.empty(); }
		uint32_t GetRevision() const { return m_revision; } // 바뀔 때마다 커짐
		glm::u8vec4 GetStyle(const BuildingRecord& record, const BuildingFacts* facts) const; // facts: 아직 읽지 못했으면 nullptr
		int32_t FindClass(const BuildingRecord& record, const BuildingFacts* facts) const;    // 등급 번호. 없으면 -1

	private:
		// 건물 하나의 색이나 숨김을 정함
		void Set(uint64_t building, const glm::u8vec4& style)
		{
			const bool isChanged = style.a == kHidden ? m_hidden.insert(building).second : m_hidden.erase(building) > 0;
			if (isChanged) m_hiddenRevision++;
			m_single[building] = style;
			m_revision++;
		}

		BuildingField m_field = BuildingField::None;       // 색칠에 쓰는 속성
		std::vector<Class> m_classes;                      // 등급. 자료 없음(높이는 추정한 높이)이 마지막
		std::vector<float> m_limits;                       // 등급 사이의 경계값
		std::unordered_map<uint64_t, glm::u8vec4> m_single; // 건물 번호 -> 하나씩 정한 색과 숨김
		std::unordered_set<uint64_t> m_hidden;              // m_single 중 숨긴 건물
		uint32_t m_revision       = 1;                      // 바뀔 때마다 커지는 번호
		uint32_t m_hiddenRevision = 1;                      // 하나씩 숨긴 건물이 바뀔 때마다 커지는 번호
	};
}
