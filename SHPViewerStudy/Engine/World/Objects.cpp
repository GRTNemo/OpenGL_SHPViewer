#include <pch.h>
#include <gdiplus.h>
#include "World/Objects.h"
#include "World/WorldScene.h"
#include "PerfStats.h"

namespace World
{
	bool Objects::Create()
	{
		if (!m_shapeProgram.Create("object.vert", "object.frag") || !m_shapeShadow.Create("object.vert", "empty.frag", "#define SHADOW\n")
			|| !m_lineProgram.Create("line.vert", "select.frag", "#define LINE\n") || !m_labelProgram.Create("label.vert", "label.frag")) return false;
		Gdiplus::GdiplusStartupInput input;
		Gdiplus::GdiplusStartup(&m_gdiplus, &input, nullptr);

		// 크기가 1인 상자, 공, 원기둥, 원뿔
		struct Vertex { glm::vec3 position, normal; };
		std::vector<Vertex> vertices;
		auto quad = [&](const Vertex& a, const Vertex& b, const Vertex& c, const Vertex& d) { for (const Vertex& v : { a, b, c, a, c, d }) vertices.push_back(v); };
		auto close = [&](int32_t kind) { m_vertexCount[kind] = static_cast<int32_t>(vertices.size()) - m_firstVertex[kind]; if (kind < 3) m_firstVertex[kind + 1] = static_cast<int32_t>(vertices.size()); };
		for (int32_t axis = 0; axis < 3; axis++) for (float side : { -0.5f, 0.5f }) {
			glm::vec3 n(0.0f), s(0.0f), t(0.0f);
			n[axis] = side; s[(axis + 1) % 3] = side; t[(axis + 2) % 3] = 0.5f;
			glm::vec3 normal = n * 2.0f;
			quad({ n - s - t, normal }, { n + s - t, normal }, { n + s + t, normal }, { n - s + t, normal });
		}
		close(0);
		constexpr int32_t around = 24, rings = 12;
		auto ball = [&](int32_t column, int32_t row) { float a = glm::two_pi<float>() * column / around, b = glm::pi<float>() * row / rings; glm::vec3 n(std::cos(a) * std::sin(b), std::sin(a) * std::sin(b), std::cos(b)); return Vertex{ n * 0.5f, n }; };
		for (int32_t row = 0; row < rings; row++) for (int32_t column = 0; column < around; column++) quad(ball(column, row), ball(column, row + 1), ball(column + 1, row + 1), ball(column + 1, row));
		close(1);
		for (float top : { 0.5f, 0.0f }) { // 윗면 반지름: 원기둥, 원뿔
			for (int32_t column = 0; column < around; column++) {
				float a = glm::two_pi<float>() * column / around, b = glm::two_pi<float>() * (column + 1) / around;
				glm::vec3 pa(std::cos(a), std::sin(a), 0.0f), pb(std::cos(b), std::sin(b), 0.0f), up(0.0f, 0.0f, 0.5f), slope(0.0f, 0.0f, 0.5f - top);
				quad({ pa * 0.5f - up, glm::normalize(pa + slope) }, { pb * 0.5f - up, glm::normalize(pb + slope) }, { pb * top + up, glm::normalize(pb + slope) }, { pa * top + up, glm::normalize(pa + slope) });
				for (const glm::vec3& p : { -up, pb * 0.5f - up, pa * 0.5f - up }) vertices.push_back({ p, { 0.0f, 0.0f, -1.0f } });
				for (const glm::vec3& p : { up, pa * top + up, pb * top + up }) vertices.push_back({ p, { 0.0f, 0.0f, 1.0f } });
			}
			close(top > 0.0f ? 2 : 3);
		}

		glGenVertexArrays(1, &m_shapeVao); glBindVertexArray(m_shapeVao);
		glGenBuffers(1, &m_shapeVertices); glBindBuffer(GL_ARRAY_BUFFER, m_shapeVertices);
		glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), vertices.data(), GL_STATIC_DRAW);
		for (GLuint i = 0; i < 2; i++) { glEnableVertexAttribArray(i); glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(i * sizeof(glm::vec3))); }
		glGenBuffers(1, &m_shapeInstances);
		glGenVertexArrays(1, &m_lineVao); glGenBuffers(1, &m_lineBuffer);
		glGenVertexArrays(1, &m_emptyVao);
		glBindVertexArray(0);
		return true;
	}

	void Objects::Destroy()
	{
		for (auto& [id, picture] : m_pictures) glDeleteTextures(1, &picture.texture);
		m_pictures.clear();
		const GLuint arrays[] = { m_shapeVao, m_lineVao, m_emptyVao }, buffers[] = { m_shapeVertices, m_shapeInstances, m_lineBuffer };
		glDeleteVertexArrays(3, arrays); glDeleteBuffers(3, buffers);
		m_shapeProgram.Destroy(); m_shapeShadow.Destroy(); m_lineProgram.Destroy(); m_labelProgram.Destroy();
		if (m_gdiplus) Gdiplus::GdiplusShutdown(m_gdiplus);
		m_gdiplus = 0;
	}

	void Objects::Prepare(const WorldScene& scene, const WorldCamera& camera, const WorldFrame& frame, float& nearest, float& farthest)
	{
		m_isChanged = false;
		for (auto& instances : m_instances) instances.clear();
		for (auto& segments : m_segments) segments.clear();
		m_labelDraws.clear();

		for (const auto& [id, shape] : m_shapes) {
			if (!shape.isVisible) continue;
			glm::mat3 turn = glm::mat3(frame.GetAxes(shape.lonLat)) * glm::mat3_cast(shape.rotation);
			Instance instance;
			for (int32_t i = 0; i < 3; i++) instance.axis[i] = turn[i] * shape.size[i];
			instance.position = glm::vec3(frame.ToWorld(shape.lonLat) - camera.m_eye);
			instance.color = shape.color;
			m_instances[static_cast<int32_t>(shape.kind)].push_back(instance);
			float distance = glm::length(instance.position), radius = glm::length(shape.size) * 0.5f;
			if (glm::dot(instance.position, glm::vec3(camera.m_forward)) > -radius) nearest = (std::min)(nearest, (std::max)(distance - radius, 0.4f));
			farthest = (std::max)(farthest, distance + radius);
		}

		for (const auto& [id, line] : m_lines) {
			std::vector<Segment>& segments = m_segments[line.isAlwaysVisible ? 1 : 0];
			glm::vec3 previous(0.0f); bool wasVisible = false;
			for (size_t i = 0; i < line.points.size(); i++) {
				glm::dvec3 point = line.points[i];
				if (line.isOnGround) point.z += scene.GetGroundHeight(point.x, point.y);
				glm::dvec3 world = frame.ToWorld(point);
				const bool isVisible = !frame.m_isGlobe || !scene.IsBeyondHorizon(world);
				glm::vec3 position(world - camera.m_eye);
				if (i > 0 && (isVisible || wasVisible)) {
					segments.push_back({ previous, position, line.color, line.width });
					glm::vec3 along = position - previous;
					float t = glm::clamp(-glm::dot(previous, along) / (std::max)(glm::dot(along, along), 1e-6f), 0.0f, 1.0f);
					nearest = (std::min)(nearest, (std::max)(glm::length(previous + along * t), 1.0f));
					farthest = (std::max)(farthest, glm::length(position));
				}
				previous = position; wasVisible = isVisible;
			}
		}

		for (auto picture = m_pictures.begin(); picture != m_pictures.end(); ) { // 지운 글자의 그림 정리
			if (m_labels.count(picture->first)) { ++picture; continue; }
			glDeleteTextures(1, &picture->second.texture);
			picture = m_pictures.erase(picture);
		}
		for (const auto& [id, label] : m_labels) {
			Picture& picture = m_pictures[id];
			if (!UpdatePicture(picture, label)) continue;
			glm::vec4 position(glm::vec2(label.lonLat), 0.0f, 0.0f);
			if (!label.isOnScreen) {
				glm::dvec3 world = frame.ToWorld(label.lonLat);
				if (frame.m_isGlobe && scene.IsBeyondHorizon(world)) continue;
				position = glm::vec4(glm::vec3(world - camera.m_eye), 1.0f);
				if (glm::dot(glm::vec3(position), glm::vec3(camera.m_forward)) <= 0.0f) continue;
			}
			m_labelDraws.push_back({ &picture, position, label.anchor, label.isOnScreen });
		}
	}

	// 글자를 어두운 테두리와 함께 그림으로 만들어 텍스처로 올림. 글이 그대로면 다시 만들지 않음
	bool Objects::UpdatePicture(Picture& picture, const Label& label)
	{
		if (label.text.empty()) return false;
		if (picture.texture && picture.text == label.text && picture.size == label.size && picture.color == label.color) return true;
		using namespace Gdiplus;
		FontFamily family(L"맑은 고딕");
		GraphicsPath path;
		StringFormat format; format.SetAlignment(StringAlignmentCenter);
		path.AddString(label.text.c_str(), -1, &family, FontStyleBold, label.size, PointF(0.0f, 0.0f), &format);
		RectF bounds; path.GetBounds(&bounds);
		const float margin = (std::max)(3.0f, label.size * 0.2f);
		const int32_t width = static_cast<int32_t>(std::ceil(bounds.Width + margin * 2.0f)), height = static_cast<int32_t>(std::ceil(bounds.Height + margin * 2.0f));
		if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return false;
		Matrix move(1.0f, 0.0f, 0.0f, 1.0f, margin - bounds.X, margin - bounds.Y);
		path.Transform(&move);

		Bitmap bitmap(width, height, PixelFormat32bppPARGB);
		Graphics graphics(&bitmap);
		graphics.SetSmoothingMode(SmoothingModeAntiAlias);
		auto channel = [](float value) { return static_cast<BYTE>(glm::clamp(value, 0.0f, 1.0f) * 255.0f); };
		Pen outline(Color(200, 15, 20, 28), (std::max)(2.5f, label.size * 0.16f)); outline.SetLineJoin(LineJoinRound);
		SolidBrush fill(Color(channel(label.color.a), channel(label.color.r), channel(label.color.g), channel(label.color.b)));
		graphics.DrawPath(&outline, &path);
		graphics.FillPath(&fill, &path);

		std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
		BitmapData data; Rect area(0, 0, width, height);
		if (bitmap.LockBits(&area, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok) return false;
		for (int32_t y = 0; y < height; y++) for (int32_t x = 0; x < width; x++) {
			const uint8_t* from = static_cast<const uint8_t*>(data.Scan0) + static_cast<ptrdiff_t>(y) * data.Stride + x * 4;
			uint8_t* to = &pixels[(static_cast<size_t>(y) * width + x) * 4];
			to[0] = from[2]; to[1] = from[1]; to[2] = from[0]; to[3] = from[3];
		}
		bitmap.UnlockBits(&data);
		if (!picture.texture) glGenTextures(1, &picture.texture);
		glBindTexture(GL_TEXTURE_2D, picture.texture);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		picture.width = width; picture.height = height; picture.text = label.text; picture.size = label.size; picture.color = label.color;
		return true;
	}

	void Objects::DrawShapes(const glm::mat4* shadowMatrix)
	{
		Program& program = shadowMatrix ? m_shapeShadow : m_shapeProgram;
		program.Use();
		if (shadowMatrix) program.Set("u_shadowMatrix", *shadowMatrix); else program.Set("u_shadowMap", 3);
		glBindVertexArray(m_shapeVao);
		glBindBuffer(GL_ARRAY_BUFFER, m_shapeInstances);
		for (int32_t kind = 0; kind < 4; kind++) {
			const std::vector<Instance>& instances = m_instances[kind];
			if (instances.empty()) continue;
			glBufferData(GL_ARRAY_BUFFER, instances.size() * sizeof(Instance), instances.data(), GL_STREAM_DRAW);
			for (GLuint i = 0; i < 5; i++) { glEnableVertexAttribArray(2 + i); glVertexAttribPointer(2 + i, i < 4 ? 3 : 4, GL_FLOAT, GL_FALSE, sizeof(Instance), reinterpret_cast<void*>(i * sizeof(glm::vec3))); glVertexAttribDivisor(2 + i, 1); }
			glDrawArraysInstanced(GL_TRIANGLES, m_firstVertex[kind], m_vertexCount[kind], static_cast<GLsizei>(instances.size()));
			PerfStats::Get().AddDraw(GL_TRIANGLES, m_vertexCount[kind] * static_cast<int32_t>(instances.size()));
		}
	}

	void Objects::DrawOverlay(int32_t width, int32_t height)
	{
		if (m_segments[0].empty() && m_segments[1].empty() && m_labelDraws.empty()) return;
		const glm::vec2 viewport(static_cast<float>(width), static_cast<float>(height));
		glDisable(GL_CULL_FACE); glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		m_lineProgram.Use(); m_lineProgram.Set("u_viewport", viewport);
		glBindVertexArray(m_lineVao);
		glBindBuffer(GL_ARRAY_BUFFER, m_lineBuffer);
		for (int32_t i = 0; i < 2; i++) {
			const std::vector<Segment>& segments = m_segments[i];
			if (segments.empty()) continue;
			if (i == 1) glDisable(GL_DEPTH_TEST);
			glBufferData(GL_ARRAY_BUFFER, segments.size() * sizeof(Segment), segments.data(), GL_STREAM_DRAW);
			const GLint sizes[] = { 3, 3, 4, 1 }; size_t offset = 0;
			for (GLuint j = 0; j < 4; j++) { glEnableVertexAttribArray(j); glVertexAttribPointer(j, sizes[j], GL_FLOAT, GL_FALSE, sizeof(Segment), reinterpret_cast<void*>(offset)); glVertexAttribDivisor(j, 1); offset += sizes[j] * sizeof(float); }
			glDrawArraysInstanced(GL_TRIANGLES, 0, 6, static_cast<GLsizei>(segments.size()));
			PerfStats::Get().AddDraw(GL_TRIANGLES, static_cast<int32_t>(segments.size()) * 6);
		}

		glDisable(GL_DEPTH_TEST);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // 글자 그림은 투명도가 이미 곱해져 있음
		m_labelProgram.Use(); m_labelProgram.Set("u_viewport", viewport); m_labelProgram.Set("u_image", 2);
		glBindVertexArray(m_emptyVao); glActiveTexture(GL_TEXTURE2);
		for (const LabelDraw& label : m_labelDraws) {
			glBindTexture(GL_TEXTURE_2D, label.picture->texture);
			m_labelProgram.Set("u_position", label.position);
			m_labelProgram.Set("u_box", glm::vec4(static_cast<float>(label.picture->width), static_cast<float>(label.picture->height), label.anchor.x, label.anchor.y));
			glDrawArrays(GL_TRIANGLES, 0, 6);
			PerfStats::Get().AddDraw(GL_TRIANGLES, 6);
		}
		glDisable(GL_BLEND); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE);
	}
}
