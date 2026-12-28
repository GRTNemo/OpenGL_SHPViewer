#pragma once
#include <map>
#include <string>
#include <variant>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include "World/GlUtil.h"
#include "World/WorldCamera.h"

// 콘텐츠가 지도 위에 올리는 물체·선·글자. 위치는 모두 (경도, 위도, 높이)로 정하므로 평면과 지구에서 같은 자리에 보인다
namespace World
{
	enum class ShapeKind { Box, Sphere, Cylinder, Cone };

	// 입체 도형 하나
	struct Shape
	{
		ShapeKind  kind = ShapeKind::Box;
		glm::dvec3 lonLat{ 0.0 };                      // 가운데 위치. 높이는 해발(m)
		glm::vec3  size{ 1.0f };                       // 동서, 남북, 위아래 길이(m)
		glm::quat  rotation{ 1.0f, 0.0f, 0.0f, 0.0f }; // 그 자리의 (동, 북, 위) 축 기준 회전
		glm::vec4  color{ 1.0f };
		bool       isVisible = true;
	};
	// 점을 차례로 이은 선
	struct Line
	{
		std::vector<glm::dvec3> points;    // (경도, 위도, 높이)
		bool      isOnGround = true;       // true면 점의 높이가 땅에서 잰 높이
		float     width = 4.0f;            // 두께 (화면 픽셀)
		glm::vec4 color{ 1.0f };
		bool      isAlwaysVisible = false; // true면 산이나 건물에 가려져도 보임
	};
	// 항상 화면을 바라보는 글자
	struct Label
	{
		std::wstring text;                 // 줄바꿈 가능
		glm::dvec3 lonLat{ 0.0 };          // 위치. isOnScreen이면 화면 위치 (-1 ~ 1, 위가 +1)
		bool      isOnScreen = false;      // true면 지도가 아니라 화면에 붙임
		float     size = 20.0f;            // 글자 높이 (화면 픽셀)
		glm::vec4 color{ 1.0f };
		glm::vec2 anchor{ 0.5f, 0.0f };    // 글 상자에서 위치에 맞출 점 (0 왼쪽·아래 ~ 1 오른쪽·위)
	};

	class WorldScene;
	// 물체·선·글자를 모아 두고 그리는 클래스
	class Objects
	{
	public:
		int32_t Add(const Shape& shape) { return Insert(m_shapes, shape); } // 돌려준 번호로 나중에 고치거나 지움
		int32_t Add(const Line& line)   { return Insert(m_lines, line); }
		int32_t Add(const Label& label) { return Insert(m_labels, label); }
		Shape* GetShape(int32_t id) { return Find(m_shapes, id); }          // 없으면 nullptr. 고치면 다음 프레임에 반영
		Line*  GetLine(int32_t id)  { return Find(m_lines, id); }
		Label* GetLabel(int32_t id) { return Find(m_labels, id); }
		bool   HasShape(int32_t id) const { return m_shapes.count(id) > 0; }
		void   Remove(int32_t id)   { m_shapes.erase(id); m_lines.erase(id); m_labels.erase(id); m_isChanged = true; }
		void   Clear()              { m_shapes.clear(); m_lines.clear(); m_labels.clear(); m_isChanged = true; }
		bool   IsChanged() const    { return m_isChanged; } // 지난 프레임 뒤로 바뀐 것이 있는지

	private:
		friend class WorldScene;
		template <class T> int32_t Insert(std::map<int32_t, T>& items, const T& item)
		{
			items[++m_lastId] = item;
			m_isChanged = true;
			return m_lastId;
		}
		// 부르는 쪽이 고칠 수 있으므로 바뀐 것으로 봄
		template <class T> T* Find(std::map<int32_t, T>& items, int32_t id)
		{
			auto item = items.find(id);
			m_isChanged = true;
			return item == items.end() ? nullptr : &item->second;
		}

		// WorldScene이 부르는 그리기
		bool Create();
		void Destroy();
		// 카메라 기준 위치 계산, 보이는 거리 범위 넓히기
		void Prepare(const WorldScene& scene, const WorldCamera& camera, const WorldFrame& frame, float& nearest, float& farthest);
		void DrawShapes(const glm::mat4* shadowMatrix);  // nullptr이 아니면 그림자 맵에 그림
		void DrawOverlay(int32_t width, int32_t height); // 선과 글자

		// 도형 하나를 그릴 때 GPU에 넘기는 값
		struct Instance
		{
			glm::vec3 axis[3];  // 회전과 크기를 곱한 축
			glm::vec3 position; // 카메라 기준 위치
			glm::vec4 color;
		};
		// 선의 한 마디를 그릴 때 GPU에 넘기는 값
		struct Segment
		{
			glm::vec3 from, to; // 카메라 기준 위치
			glm::vec4 color;
			float width;        // 화면 픽셀
		};
		// 글자를 그려 둔 그림. 글, 크기, 색이 바뀌면 다시 만듦
		struct Picture
		{
			GLuint  texture = 0;
			int32_t width = 0, height = 0; // 화면 픽셀
			std::wstring text;
			float size = 0.0f;
			glm::vec4 color{ 0.0f };
		};
		// 이번 프레임에 그릴 글자
		struct LabelDraw
		{
			Picture*  picture;
			glm::vec4 position; // w가 1이면 카메라 기준 위치, 0이면 화면 위치
			glm::vec2 anchor;
			bool isOnScreen;
		};
		bool UpdatePicture(Picture& picture, const Label& label); // 그릴 것이 없으면 false

		std::map<int32_t, Shape>   m_shapes;   // 번호 -> 도형
		std::map<int32_t, Line>    m_lines;    // 번호 -> 선
		std::map<int32_t, Label>   m_labels;   // 번호 -> 글자
		std::map<int32_t, Picture> m_pictures; // 글자 번호 -> 그림
		int32_t m_lastId    = 0;               // 마지막으로 준 번호. 세 종류가 함께 사용
		bool    m_isChanged = false;           // Prepare를 부르면 false로 돌아감

		Program m_shapeProgram, m_shapeShadow, m_lineProgram, m_labelProgram;
		GLuint  m_shapeVao       = 0;
		GLuint  m_shapeVertices  = 0; // 네 도형의 정점을 이어 붙인 버퍼
		GLuint  m_shapeInstances = 0; // 도형마다 다른 값(Instance) 버퍼
		GLuint  m_lineVao        = 0;
		GLuint  m_lineBuffer     = 0; // Segment 버퍼
		GLuint  m_emptyVao       = 0; // 정점 버퍼 없이 그리는 글자용
		int32_t m_firstVertex[4] = {}, m_vertexCount[4] = {}; // ShapeKind마다 m_shapeVertices 안의 시작과 개수
		std::vector<Instance>  m_instances[4]; // ShapeKind마다 이번 프레임에 그릴 도형
		std::vector<Segment>   m_segments[2];  // 가려지는 선, 항상 보이는 선
		std::vector<LabelDraw> m_labelDraws;   // 이번 프레임에 그릴 글자
		ULONG_PTR m_gdiplus = 0;               // GDI+ 시작 때 받은 값. 끝낼 때 사용
	};
}
