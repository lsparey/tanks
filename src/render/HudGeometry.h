#pragma once

#include <string_view>
#include <vector>
#include <glm/glm.hpp>

// CPU geometry shared by the live renderer, layout tests and preview exporter.
// NDC uses +Y up. Colours are sRGB, as they look on screen; hud.vert converts them.
class HudGeometry {
public:
    struct Vertex { glm::vec2 position; glm::vec4 color; };
    // The lettering is vertex-hungry (~250 vertices per glyph); the pause
    // menu's Help page over a full combat HUD is the sizing case.
    static constexpr size_t kMaxVertices = 393216;
    void begin();
    // The window's size, which edges need to be drawn sharp.
    void setViewport(glm::vec2 pixels) { viewport_ = pixels; }
    void addQuad(glm::vec2 center, glm::vec2 halfSize, glm::vec3 color, float opacity = 1);
    void addTriangle(glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec3 color, float opacity = 1);
    void addLine(const std::vector<glm::vec2>& points, bool closed, float widthPixels, glm::vec3 color, float opacity = 1);
    // Capitals seven units tall from the top-left origin; pixelSize is one unit in NDC.
    void addText(std::string_view text, glm::vec2 origin, glm::vec2 pixelSize, glm::vec3 color);
    // In the same units. Letters differ in width; digits do not.
    static float textWidth(std::string_view text);
    // Characters asked for since begin() that the lettering does not have.
    int missingGlyphs() const { return missingGlyphs_; }
    const std::vector<Vertex>& vertices() const { return pending_; }
protected:
    std::vector<Vertex> pending_;
private:
    void reserve(size_t vertices);
    void stroke(const std::vector<glm::vec2>& pixels, bool closed, float width, glm::vec4 color);
    glm::vec2 viewport_{1280, 720};
    int missingGlyphs_ = 0;
};
