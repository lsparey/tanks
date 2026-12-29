#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "../render/HudGeometry.h"

// The look shared by everything drawn through HudGeometry: the combat display,
// both menus and the loading screen. Flat dark panels without borders, off-white
// lettering in four sizes, and one highlight colour.
namespace HudStyle {
inline const glm::vec3 white(.93f,.94f,.90f), grey(.71f,.74f,.69f), dim(.36f,.38f,.35f);
inline const glm::vec3 accent(.97f,.74f,.26f), warn(.95f,.38f,.27f);
inline const glm::vec3 panel(.055f,.065f,.055f), raised(.13f,.145f,.13f), hover(.19f,.21f,.19f);
// Letter heights are seven times these: about 10, 12, 17 and 28 pixels at 720p.
inline constexpr float small=1.35f, body=1.65f, heading=2.4f, large=3.9f;

// Logical-pixel scale for a viewport: the canvas is vp/scale, which this
// formula pins to at least 1000x700 for any real viewport (x-bound cases
// give exactly 1000 wide, y-bound exactly 700 tall), so fixed layouts that
// fit that box fit everywhere. It keeps growing with the window, so everything
// takes up the same share of a 4K screen as of a small one.
inline float canvasScale(glm::vec2 viewportPixels) {
    return std::min(viewportPixels.x/1000.f,viewportPixels.y/700.f);
}

inline std::string fixed(float value, int decimals=0) {
    char buffer[32];
    std::snprintf(buffer,sizeof(buffer),"%.*f",decimals,value);
    return buffer;
}

// Width in logical pixels.
inline float textWidth(std::string_view text, float pixel) { return HudGeometry::textWidth(text)*pixel; }
}

struct HudCanvas {
    HudGeometry& hud;
    glm::vec2 viewport, size, origin{0};
    float scale;

    // Fills the window, for the combat display and pause menu.
    HudCanvas(HudGeometry& geometry, glm::vec2 viewportPixels)
        : hud(geometry), viewport(viewportPixels), size(viewportPixels/HudStyle::canvasScale(viewportPixels)),
          scale(HudStyle::canvasScale(viewportPixels)) { hud.setViewport(viewport); }
    // A fixed page centred in the window, for the start menu and loading screen.
    HudCanvas(HudGeometry& geometry, glm::vec2 viewportPixels, glm::vec2 page)
        : hud(geometry), viewport(viewportPixels), size(page),
          scale(std::min(viewportPixels.x/page.x,viewportPixels.y/page.y)) {
        origin=(viewport-size*scale)*.5f;
        hud.setViewport(viewport);
    }

    glm::vec2 ndc(glm::vec2 p) const {
        p=(origin+p*scale)/viewport;
        return {2*p.x-1,1-2*p.y};
    }
    // Edges land on whole pixels, which keeps panels and thin rules crisp.
    void rect(float x, float y, float w, float h, glm::vec3 color, float alpha=1) {
        glm::vec2 a=glm::round(origin+glm::vec2(x,y)*scale), b=glm::round(origin+glm::vec2(x+w,y+h)*scale);
        glm::vec2 center=(a+b)/viewport;
        hud.addQuad({center.x-1,1-center.y},(b-a)/viewport,color,alpha);
    }
    void text(std::string_view value, float x, float y, float pixel=HudStyle::body, glm::vec3 color=HudStyle::white) {
        hud.addText(value,ndc({x,y}),2.f*pixel*scale/viewport,color);
    }
    void centered(std::string_view value, float x, float y, float pixel=HudStyle::body, glm::vec3 color=HudStyle::white) {
        text(value,x-HudStyle::textWidth(value,pixel)/2,y,pixel,color);
    }
    void right(std::string_view value, float x, float y, float pixel=HudStyle::body, glm::vec3 color=HudStyle::white) {
        text(value,x-HudStyle::textWidth(value,pixel),y,pixel,color);
    }
    void path(std::vector<glm::vec2> points, bool closed, float width, glm::vec3 color, float alpha=1) {
        for (glm::vec2& p : points) p=ndc(p);
        hud.addLine(points,closed,width*scale,color,alpha);
    }
    void line(glm::vec2 a, glm::vec2 b, float width, glm::vec3 color, float alpha=1) {
        path({a,b},false,width,color,alpha);
    }
    // Translucent backing keeps text legible over bright terrain.
    void chip(float x,float y,float w,float h,float alpha=.8f) { rect(x,y,w,h,HudStyle::panel,alpha); }
    // One label and its value, as an instrument shows them.
    void reading(std::string_view label, std::string_view value, float x, float y, glm::vec3 color=HudStyle::white) {
        text(label,x,y,HudStyle::small,HudStyle::grey);
        text(value,x,y+17,HudStyle::heading,color);
    }
    // A gauge in `segments` equal cells, filled from the left, or from the right
    // when mirrored for the opponent.
    void gauge(float x,float y,float w,float h,int segments,float fraction,glm::vec3 color,bool mirrored=false) {
        segments=std::max(segments,1);
        const float gap=2, cell=(w-gap*(segments-1))/segments;
        const float filled=glm::clamp(fraction,0.f,1.f)*segments;
        for (int i=0;i<segments;++i) {
            const float cx=x+i*(cell+gap);
            const float part=glm::clamp(filled-float(mirrored ? segments-1-i : i),0.f,1.f);
            rect(cx,y,cell,h,HudStyle::white,.16f);
            if (part>0) rect(mirrored ? cx+cell*(1-part) : cx,y,cell*part,h,color);
        }
    }
    // A menu choice: a flat plate, lighter under the mouse, with a bar down its
    // left side when it has the keyboard focus or is the current choice.
    void button(float x,float y,float w,float h,bool marked,bool hovered) {
        rect(x,y,w,h,hovered ? HudStyle::hover : HudStyle::raised);
        if (marked) rect(x,y,3,h,HudStyle::accent);
    }
};
