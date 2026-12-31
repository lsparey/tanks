#include "CombatHud.h"

#include "HudCanvas.h"
#include "PauseMenu.h"
#include "PowerUpIcon.h"
#include "../scene/CrateTextureGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace CombatHud {
using namespace HudStyle;

glm::vec2 mapPosition(glm::vec3 position, float boundaryHalfExtent) {
    float half=std::max(boundaryHalfExtent,.001f);
    return glm::clamp(glm::vec2(position.x,position.z)/half,-1.f,1.f)*.5f+glm::vec2(.5f);
}

glm::vec2 mapDirection(glm::vec3 direction) {
    glm::vec2 flat(direction.x,direction.z);
    return flat/std::max(glm::length(flat),.001f);
}

float headingDegrees(glm::vec3 direction) {
    return std::fmod(glm::degrees(std::atan2(direction.x,-direction.z))+360.f,360.f);
}

namespace {
constexpr float kMargin=20, kPad=12, kVitalsWidth=300, kVitalsHeight=88;
constexpr float kSpeedHeight=50, kSlot=52, kBarTop=kSpeedHeight+8+kSlot+34;  // up from the margin, with its caption

// A tank's condition. The opponent's is a mirror image of the player's, so the
// two face each other across the bottom of the screen.
void vitals(HudCanvas& c, float x, bool mirrored, std::string_view name, const State::CombatantHud& tank) {
    constexpr float kWidth=kVitalsWidth, kHeight=kVitalsHeight, kLabel=52, kValue=44, kRow=18;
    if (mirrored) x-=kWidth;
    const float y=c.size.y-kMargin-kHeight, bar=kWidth-2*kPad-kLabel-kValue;
    c.chip(x,y,kWidth,kHeight);
    const float outer=mirrored ? x+kWidth-kPad : x+kPad;
    auto atOuter=[&](std::string_view text,float ty,float size,glm::vec3 color) {
        mirrored ? c.right(text,outer,ty,size,color) : c.text(text,outer,ty,size,color);
    };
    atOuter(name,y+kPad,body,tank.alive ? white : warn);
    const float barX=x+kPad+(mirrored ? kValue : kLabel);
    float row=y+kPad+22;
    auto line=[&](std::string_view label,const std::string& value,bool low) {
        atOuter(label,row,small,grey);
        const glm::vec3 color=low ? warn : white;
        mirrored ? c.text(value,x+kPad,row,small,color) : c.right(value,x+kWidth-kPad,row,small,color);
        row+=kRow;
        return color;
    };
    const float hull=tank.healthMax>0 ? tank.health/tank.healthMax : 0;
    const float fuel=tank.fuelCapacity>0 ? tank.fuelRemaining/tank.fuelCapacity : 0;
    glm::vec3 color=line("HULL",fixed(std::max(0.f,std::ceil(hull*100-.01f)))+"%",hull<.34f);
    c.gauge(barX,row-kRow,bar,9,std::max(1,int(std::round(tank.healthMax))),hull,color,mirrored);
    color=line("FUEL",fixed(tank.fuelRemaining),fuel<=.25f);
    c.gauge(barX,row-kRow,bar,9,1,fuel,color,mirrored);
    line("SHELLS",std::to_string(tank.shellsRemaining),tank.shellsRemaining==0);
    const int total=std::clamp(std::max(tank.shellsRemaining,tank.shellsPerTurn),1,6);
    const float shells=total*14.f-2;
    c.gauge(mirrored ? barX+bar-shells : barX,row-kRow,shells,9,total,float(tank.shellsRemaining)/total,white,mirrored);
}

// An open eye while the other side can see this tank, and one struck through while it cannot.
constexpr float kEyeWidth=30;
void eye(HudCanvas& c, glm::vec2 centre, bool open, glm::vec3 color) {
    constexpr float kHalfWidth=kEyeWidth/2, kHalfHeight=9;
    constexpr int kSteps=12;
    std::vector<glm::vec2> lids;
    for (int i=0;i<2*kSteps;++i) {  // over the top, then back underneath
        const float along=i<kSteps ? -1+2.f*i/kSteps : 1-2.f*(i-kSteps)/kSteps;
        const float bulge=1-along*along;
        lids.push_back(centre+glm::vec2(along*kHalfWidth,(i<kSteps ? -bulge : bulge)*kHalfHeight));
    }
    c.path(lids,true,2.2f,color);
    std::vector<glm::vec2> iris;
    for (int i=0;i<16;++i) iris.push_back(centre+2.1f*glm::vec2(std::cos(i*6.2831853f/16),std::sin(i*6.2831853f/16)));
    c.path(iris,true,4.2f,color);
    if (!open) c.line(centre+glm::vec2(-12,11),centre+glm::vec2(12,-11),2.6f,color);
}

// Which way the gun points relative to the hull, which is drawn facing up.
void turretDial(HudCanvas& c, glm::vec2 centre, float turretYaw) {
    c.path({centre+glm::vec2(-7,-12),centre+glm::vec2(7,-12),centre+glm::vec2(7,12),centre+glm::vec2(-7,12)},
           true,1.4f,grey);
    // Positive yaw traverses left (Tank::Controls::turretLeft).
    const glm::vec2 barrel(-std::sin(turretYaw),-std::cos(turretYaw));
    c.line(centre-barrel*3.f,centre+barrel*3.f,7,white);
    c.line(centre,centre+barrel*17.f,2,white);
}

std::string signedDegrees(float radians) {
    const float degrees=std::round(glm::degrees(radians)*10)/10;
    return (degrees<0 ? "-" : "+")+fixed(std::abs(degrees),1)+"^";
}

// Gunner's sight (gun view only, no reticle while driving). The tip of the chevron
// is where the gun points, with a mil scale either side; it does not predict the
// fall of shot. An arc beside it shows how high the gun is within its travel. The middle is kept clear for the target.
void gunSight(HudCanvas& c, const State& s) {
    if (!s.gunSight || s.aimClip.w<=.01f) return;
    const glm::vec2 aim=glm::vec2(s.aimClip)/s.aimClip.w;
    if (std::abs(aim.x)>=.94f || std::abs(aim.y)>=.84f) return;
    const glm::vec2 p((aim.x+1)*c.size.x/2,(1-aim.y)*c.size.y/2);
    // Canvas pixels per radian at the centre of the view.
    const float pixelsPerRadian=(s.focalLength>0 ? s.focalLength : 1.7f)*c.size.y/2;
    const glm::vec3 mark=s.rangeOnTarget ? warn : white;
    struct Stroke { std::vector<glm::vec2> points; float width; glm::vec3 color; float alpha; };
    std::vector<Stroke> strokes;
    auto stroke=[&](std::vector<glm::vec2> points,float width,glm::vec3 color=white,float alpha=1) {
        for (glm::vec2& point : points) point+=p;
        strokes.push_back({std::move(points),width,color,alpha});
    };

    stroke({{-8,10},{0,0},{8,10}},2,mark);
    constexpr float kGap=26,kEnd=108;
    // Mil ticks: the finest step that stays legible, every fifth one long.
    float mils=5;
    for (float candidate : {5.f,10.f,20.f,50.f}) {
        mils=candidate;
        if (candidate*pixelsPerRadian/1000>=9) break;
    }
    const float spacing=mils*pixelsPerRadian/1000;
    for (float side : {-1.f,1.f}) {
        stroke({{side*kGap,0},{side*kEnd,0}},1.3f);
        for (int i=int(std::ceil(kGap/spacing));i*spacing<=kEnd;++i)
            stroke({{side*i*spacing,0},{side*i*spacing,i%5==0 ? 8.f : 4.f}},1.2f);
    }
    stroke({{0,kGap},{0,kGap+34}},1.3f);
    // The laser is on the opponent: corners close round the middle.
    if (s.rangeOnTarget)
        for (float x : {-1.f,1.f}) for (float y : {-1.f,1.f}) stroke({{x*30,y*22},{x*42,y*22},{x*42,y*12}},2,warn);

    // Angles are clockwise from the right, as y points down.
    constexpr float kRing=150,kSpan=.56f;
    auto at=[](float angle,float radius) { return glm::vec2(std::cos(angle),std::sin(angle))*radius; };
    auto arc=[&](float from,float to) {
        std::vector<glm::vec2> points;
        for (int i=0;i<=24;++i) points.push_back(at(glm::mix(from,to,i/24.f),kRing));
        return points;
    };
    auto elevation=[&](float radians) {
        const float travel=std::max(s.gunHighest-s.gunLowest,.001f);
        return glm::mix(kSpan,-kSpan,glm::clamp((radians-s.gunLowest)/travel,0.f,1.f));
    };
    stroke(arc(kSpan,-kSpan),1.4f,white,.6f);
    const float level=elevation(0), gun=elevation(s.gunElevation);
    stroke({at(level,kRing-6),at(level,kRing+3)},1.4f);
    stroke({at(gun,kRing-9),at(gun,kRing+3)},4);

    for (const auto& st : strokes) c.path(st.points,false,st.width+2,panel,.55f*st.alpha);
    for (const auto& st : strokes) c.path(st.points,false,st.width,st.color,st.alpha);

    constexpr float kBox=88,kBoxH=46;
    const float rx=p.x+kRing+14, top=p.y-kBoxH/2;
    c.chip(rx,top,kBox,kBoxH);
    c.reading("GUN",signedDegrees(s.gunElevation),rx+10,top+8);
    char range[8]="----";
    if (s.rangeMeters>=0) std::snprintf(range,sizeof(range),"%d M",std::min(int(std::round(s.rangeMeters)),9999));
    const float below=p.y+72;
    c.chip(p.x-kBox/2,below,kBox,kBoxH);
    c.centered(s.rangeOnTarget ? "TANK" : "RANGE",p.x,below+8,small,s.rangeOnTarget ? warn : grey);
    c.centered(range,p.x,below+25,heading,mark);
}

void mortarSight(HudCanvas& c, const State& s) {
    if (!s.mortar || s.mortar->clip.w<=.01f) return;
    const auto& m=*s.mortar;
    auto pixel=[&](glm::vec4 clip) { return glm::vec2((clip.x/clip.w+1)*c.size.x/2,(1-clip.y/clip.w)*c.size.y/2); };
    const glm::vec3 color=m.tooClose ? warn : white;
    float lowest=0;
    auto ring=[&](std::span<const glm::vec4> clip,float width,glm::vec3 shade,float alpha) {
        std::vector<glm::vec2> points;
        for (const auto& at : clip) {
            if (at.w<=.01f) return;
            points.push_back(pixel(at));
            lowest=std::max(lowest,points.back().y);
        }
        if (points.empty()) return;
        c.path(points,true,width+2,panel,.5f*alpha);
        c.path(points,true,width,shade,alpha);
    };
    ring(m.blastRing,1.3f,m.tooClose ? warn : accent,.75f);
    ring(m.scatterRing,2.2f,color,1);
    const glm::vec2 p=pixel(m.clip);
    for (float width : {3.6f,1.6f}) for (glm::vec2 way : {glm::vec2(1,0),glm::vec2(-1,0),glm::vec2(0,1),glm::vec2(0,-1)})
        c.line(p+way*4.f,p+way*13.f,width,width>2 ? panel : color);
    // Clear of the speed and power-ups along the bottom.
    constexpr float kWidth=286,kHeight=46;
    const float x=glm::clamp(p.x-kWidth/2,kMargin,c.size.x-kMargin-kWidth), y=std::min(lowest+14,c.size.y-kMargin-kBarTop-kHeight);
    c.chip(x,y,kWidth,kHeight);
    if (m.tooClose) { c.centered("TOO CLOSE TO FIRE",x+kWidth/2,y+16,body,warn); return; }
    c.reading("RANGE",fixed(m.distance)+" M",x+12,y+8);
    c.reading("FLIGHT",fixed(m.seconds,1)+" S",x+108,y+8);
    c.reading("SCATTER",fixed(m.scatter,1)+" M",x+200,y+8);
}

// What the player holds. A lit slot is part of the next shot, which is spelled out above.
void actionBar(HudCanvas& c, const State& s) {
    if (s.items.empty()) return;
    constexpr float kGap=6, kApart=14, kPassive=44;
    float width=0;
    bool passives=false;
    for (const auto& item : s.items) {
        width+=(width>0 ? item.passive && !passives ? kApart : kGap : 0)+(item.passive ? kPassive : kSlot);
        passives=passives || item.passive;
    }
    const float bottom=c.size.y-kMargin-kSpeedHeight-8;
    float x=c.size.x/2-width/2;
    std::string next;
    int slot=0;
    passives=false;
    for (const auto& item : s.items) {
        if (item.passive && !passives && slot>0) x+=kApart-kGap;
        passives=passives || item.passive;
        const float size=item.passive ? kPassive : kSlot, y=bottom-size;
        const bool lit=item.active && !item.passive, held=item.count>0;
        c.chip(x,y,size,size,item.passive ? .55f : .8f);
        if (lit) {
            c.rect(x,y,size,size,accent,.22f);
            c.path({{x+1,y+1},{x+size-1,y+1},{x+size-1,y+size-1},{x+1,y+size-1}},true,2,accent);
            next+=(next.empty() ? "" : " + ")+std::string(PowerUpIcon::name(item.type));
        }
        PowerUpIcon::draw(c,{x+size/2+(item.passive ? 0.f : 3.f),y+size/2+(item.passive ? -2.f : 1.f)},item.passive ? 12.f : 15.f,item.type,held ? 1.f : .22f);
        if (!item.passive) {
            const glm::vec3 color=held ? accent : dim;
            if (s.device==InputDevice::Keyboard) c.text(std::to_string(slot+1),x+5,y+5,small,color);
            else {
                // The way to press on the D-pad: left, up, right, down. With a shaft, as a
                // bare triangle this small seems to point three ways at once.
                constexpr glm::vec2 kWays[]={{-1,0},{0,-1},{1,0},{0,1}};
                const glm::vec2 way=kWays[std::min(slot,3)], side(-way.y,way.x), at(x+10.5f,y+10.5f), neck=at+way*.5f;
                c.line(at-way*7.f,neck+way*.5f,3,color);
                c.hud.addTriangle(c.ndc(at+way*7.f),c.ndc(neck-side*5.5f),c.ndc(neck+side*5.5f),color);
            }
            ++slot;
        }
        if (item.count>1) c.right(std::to_string(item.count),x+size-5,y+size-14,small,white);
        x+=size+kGap;
    }
    if (next.empty()) return;
    const float half=textWidth(next,small)/2+kPad, top=bottom-kSlot-30;
    c.chip(c.size.x/2-half,top,2*half,24);
    c.centered(next,c.size.x/2,top+7,small,accent);
}

// After holding ground: any power-up, by its number or from the list.
void supply(HudCanvas& c, const State& s) {
    if (!s.supplyFocus) return;
    constexpr float kWidth=420,kRow=40,kTop=56;
    const float height=kTop+kRow*kPowerUpOrder.size()+34, x=c.size.x/2-kWidth/2, y=(c.size.y-height)*.38f;
    c.chip(x,y,kWidth,height,.92f);
    c.centered("RESUPPLY: CHOOSE ONE",c.size.x/2,y+20,heading,accent);
    for (size_t i=0;i<kPowerUpOrder.size();++i) {
        const float row=y+kTop+kRow*i;
        c.button(x+kPad,row,kWidth-2*kPad,kRow-4,int(i)==*s.supplyFocus,int(i)==*s.supplyFocus);
        if (s.device==InputDevice::Keyboard) c.text(std::to_string(i+1),x+kPad+12,row+12,body,accent);
        PowerUpIcon::draw(c,{x+kPad+50,row+(kRow-4)/2},12,kPowerUpOrder[i]);
        c.text(PowerUpIcon::name(kPowerUpOrder[i]),x+kPad+76,row+6,body,white);
        c.text(PowerUpIcon::brief(kPowerUpOrder[i]),x+kPad+76,row+22,small,grey);
    }
    const ButtonNames& names=buttonNames(s.device);
    c.centered(s.device==InputDevice::Keyboard ? std::string("PRESS 1 TO 6, OR UP / DOWN AND ENTER") : std::string("D-PAD  MOVE      ")+names.select+"  CHOOSE",c.size.x/2,y+height-22,small,grey);
}

// What a crate held, on a plate over the tank with its name.
void pickup(HudCanvas& c, const State& s) {
    if (!s.pickup || !s.pickup->named || s.pickup->clip.w<=.01f) return;
    const glm::vec2 ndc=glm::vec2(s.pickup->clip)/s.pickup->clip.w;
    const char* name=PowerUpIcon::name(s.pickup->type);
    const glm::vec2 half(textWidth(name,body)/2+kPad,13), margin=half+kMargin;
    const glm::vec2 p=glm::clamp(glm::vec2((ndc.x+1)*c.size.x/2,(1-ndc.y)*c.size.y/2),margin,c.size-margin);
    c.chip(p.x-half.x,p.y-half.y,half.x*2,half.y*2);
    c.centered(name,p.x,p.y-6,body,white);
}

// The whole playable area from above: the crates, and the opponent as far as the
// player knows (see Sighting).
float map(HudCanvas& c, const State& s) {
    constexpr float kSize=150;
    const float x=c.size.x-kMargin-kSize, y=kMargin;
    c.chip(x,y,kSize,kSize+26);
    c.rect(x,y+kSize/2,kSize,1,white,.12f);
    c.rect(x+kSize/2,y,1,kSize,white,.12f);
    c.centered("N",x+kSize/2,y+6,small,grey);
    auto point=[&](glm::vec3 p) { return glm::vec2(x+8,y+8)+mapPosition(p,s.boundaryHalfExtent)*(kSize-16); };
    for (const auto& target : s.targets) {
        if (!target.alive) continue;
        const glm::vec2 p=point(target.position);
        c.rect(p.x-2,p.y-2,4,4,accent);
    }
    // A tank, pointing the way its hull does.
    auto arrow=[&](glm::vec3 position,glm::vec3 forward) {
        const glm::vec2 at=point(position), ahead=mapDirection(forward), side(-ahead.y,ahead.x);
        return std::vector<glm::vec2>{at+ahead*7.f,at-ahead*5.f-side*4.5f,at-ahead*5.f+side*4.5f};
    };
    auto solid=[&](const std::vector<glm::vec2>& p,glm::vec3 color) { c.hud.addTriangle(c.ndc(p[0]),c.ndc(p[1]),c.ndc(p[2]),color); };
    if (s.opponent) {
        const auto shape=arrow(s.opponent->position,s.opponent->forward);
        if (s.opponent->inView) solid(shape,warn);
        else c.path(shape,true,1.6f,warn);
    }
    const glm::vec2 player=point(s.position);
    const glm::vec2 end=glm::clamp(player+mapDirection(s.aimDirection)*18.f,{x+1,y+1},{x+kSize-1,y+kSize-1});
    if (s.mortar) {
        const glm::vec2 at=point(s.mortar->at);
        for (glm::vec2 way : {glm::vec2(1,0),glm::vec2(0,1)}) c.line(at-way*5.f,at+way*5.f,1.4f,s.mortar->tooClose ? warn : white);
    } else c.line(player,end,1.4f,white);
    solid(arrow(s.position,s.forward),white);
    c.rect(x,y+kSize,kSize,1,white,.12f);
    char heading[8];
    std::snprintf(heading,sizeof(heading),"%03d^",int(std::round(headingDegrees(s.forward)))%360);
    c.text("HEADING",x+10,y+kSize+9,small,grey);
    c.right(heading,x+kSize-10,y+kSize+9,small,white);
    return y+kSize+26;
}

void banner(HudCanvas& c, std::string_view caption, std::string_view score, std::string_view hint) {
    const float width=std::max({textWidth(caption,large),textWidth(hint,body),textWidth(score,body)})+64;
    const float height=68.f+(score.empty() ? 0.f : 28.f)+(hint.empty() ? 0.f : 28.f);
    const float x=c.size.x/2, y=c.size.y*.24f;
    c.chip(x-width/2,y,width,height);
    c.centered(caption,x,y+20,large,accent);
    if (!score.empty()) c.centered(score,x,y+66,body,white);
    if (!hint.empty()) c.centered(hint,x,y+(score.empty() ? 66 : 94),body,grey);
}
}  // namespace

void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& s) {
    if (viewportPixels.x<=0 || viewportPixels.y<=0) return;
    HudCanvas c(hud,viewportPixels);
    const float w=c.size.x,h=c.size.y;

    // Top left: how to get help, and the camera when it is not the usual one.
    const ButtonNames& names=buttonNames(s.device);
    const std::string hint=std::string(names.help)+(s.help ? "  HIDE CONTROLS" : "  CONTROLS");
    c.chip(kMargin,kMargin,std::max(textWidth(hint,small),textWidth(s.camera,body))+2*kPad,s.camera.empty() ? 26.f : 46.f);
    c.text(hint,kMargin+kPad,kMargin+8,small,grey);
    // "SHARE  CONTROLS" would read as an instruction, so a controller's button stands out.
    if (s.device!=InputDevice::Keyboard) c.text(names.help,kMargin+kPad,kMargin+8,small,accent);
    if (!s.camera.empty()) c.text(s.camera,kMargin+kPad,kMargin+25,body);

    // Top centre: whose turn it is, or in free play how many crates are gone.
    if (s.matchActive) {
        if (!s.turnLabel.empty()) {
            // With it, whether the other side can see the player's tank.
            const std::string_view seen=!s.playerSeen ? "" : *s.playerSeen ? "SPOTTED" : "HIDDEN";
            constexpr float kGap=18, kToWord=9;
            const float label=textWidth(s.turnLabel,heading);
            const float width=label+40+(seen.empty() ? 0 : 2*kGap+1+kEyeWidth+kToWord+textWidth(seen,heading)), x=w/2-width/2;
            c.chip(x,kMargin,width,38);
            c.text(s.turnLabel,x+20,kMargin+11,heading,accent);
            if (!seen.empty()) {
                const float rule=x+20+label+kGap;
                c.rect(rule,kMargin+8,1,22,white,.25f);
                eye(c,{rule+1+kGap+kEyeWidth/2,kMargin+19},*s.playerSeen,accent);
                c.text(seen,rule+1+kGap+kEyeWidth+kToWord,kMargin+11,heading,accent);
            }
        }
        float top=kMargin+46;
        if (s.mustFire && !s.supplyFocus) {
            const int shells=s.playerCombat.shellsRemaining;
            const std::string what=shells>1 ? "FIRE YOUR "+std::to_string(shells)+" SHELLS, OR END YOUR TURN" : "FIRE, OR END YOUR TURN";
            const float key=textWidth(names.fire,body)+10, line=key+textWidth(what,body);
            const float half=std::max(line,textWidth("OUT OF FUEL",body))/2;
            c.chip(w/2-half-kPad,top,2*(half+kPad),50);
            c.centered("OUT OF FUEL",w/2,top+9,body,warn);
            c.text(names.fire,w/2-line/2,top+29,body,accent);
            c.text(what,w/2-line/2+key,top+29,body,white);
            top+=58;
        }
        if (s.endTurn && !s.showMatchStartBanner && !s.showMatchOverBanner) {
            const std::string key=std::string("HOLD ")+names.endTurn;
            const std::string_view what=s.endTurn->holdsGround ? "END TURN UNSEEN: CHOOSE A POWER-UP NEXT TURN"
                : s.endTurn->resupplied ? "END TURN (JUST RESUPPLIED: NO POWER-UP)"
                : s.endTurn->spotted ? "END TURN (SEEN THIS TURN: NO POWER-UP)" : "END TURN";
            const float line=textWidth(key,small)+10+textWidth(what,small), x=w/2-line/2-kPad, width=line+2*kPad;
            c.chip(x,top,width,26);
            if (s.endTurn->progress>0) c.rect(x,top+23,width*std::min(s.endTurn->progress,1.f),3,accent);
            c.text(key,x+kPad,top+8,small,accent);
            c.right(what,x+width-kPad,top+8,small,s.endTurn->holdsGround ? white : grey);
            top+=34;
        }
        if (!s.hitText.empty() && !s.showMatchStartBanner && !s.showMatchOverBanner && !s.supplyFocus) {
            const std::string_view tracks=!s.tracksHit ? "" : s.tracksNow ? "TRACKS DAMAGED: HALF FUEL THIS TURN" : "TRACKS DAMAGED: HALF FUEL NEXT TURN";
            const float half=std::max(textWidth(s.hitText,body),textWidth(tracks,small))/2+kPad;
            c.chip(w/2-half,top,2*half,tracks.empty() ? 30.f : 48.f);
            c.centered(s.hitText,w/2,top+9,body,s.hitOnPlayer ? warn : white);
            if (!tracks.empty()) c.centered(tracks,w/2,top+30,small,accent);
        }
        if (s.showMatchStartBanner) banner(c,"MATCH START",s.scoreText,"");
        else if (s.showMatchOverBanner) banner(c,s.matchOverText,s.scoreText,std::string(names.restart)+"  PLAY AGAIN     "+names.change+"  CHANGE LEVEL OR PLAYERS");
    } else if (!s.targets.empty()) {
        const size_t remaining=std::count_if(s.targets.begin(),s.targets.end(),[](const Box& b){return b.alive;});
        const std::string count=remaining==0 ? "ALL CRATES DESTROYED"
            : "CRATES  "+std::to_string(s.targets.size()-remaining)+" / "+std::to_string(s.targets.size());
        const float width=textWidth(count,body)+2*kPad;
        c.chip(w/2-width/2,kMargin,width,28);
        c.centered(count,w/2,kMargin+8,body,remaining==0 ? accent : white);
    }

    gunSight(c,s);
    mortarSight(c,s);
    actionBar(c,s);
    pickup(c,s);
    supply(c,s);

    // Bottom centre: speed and gun. The sight carries the gun's own readings.
    const bool driving=!s.gunSight;
    const float width=driving ? 244.f : 148.f, height=kSpeedHeight, x=w/2-width/2, y=h-kMargin-height;
    c.chip(x,y,width,height);
    turretDial(c,{x+27,y+height/2+2},s.turretYaw);
    const int speed=int(std::round(std::abs(s.speed)*3.6f));
    c.reading(s.speed<-.05f ? "REVERSE" : "SPEED",std::to_string(speed),x+54,y+9);
    c.text("KM/H",x+54+textWidth(std::to_string(speed),heading)+5,y+26+7*(heading-small),small,grey);
    if (driving) {
        c.reading("GUN",signedDegrees(s.gunElevation),x+154,y+9);
    }
    if (s.matchActive) {
        vitals(c,kMargin,false,s.playerName,s.playerCombat);
        if (s.opponentPresent) vitals(c,w-kMargin,true,s.opponentName,s.opponentCombat);
    }

    const float below=map(c,s)+8;
    if (s.diagnostics) {
        constexpr float kWidth=150;
        const float dx=w-kMargin-kWidth;
        float dy=below+9;
        c.chip(dx,below,kWidth,s.gpuMs>0 ? 78 : 62);
        auto line=[&](std::string_view label,const std::string& value) {
            c.text(label,dx+10,dy,small,grey);
            c.right(value,dx+kWidth-10,dy,small,white);
            dy+=17;
        };
        line("FPS",fixed(s.fps));
        if (s.gpuMs>0) line("GPU",fixed(s.gpuMs,1)+" MS");
        line("TREE LOD",s.treeLod ? "ON" : "OFF");
        line("REFLECTIONS",s.reflectionRays ? "ON" : "OFF");
    }
    if (s.help) {
        // Same table as the pause menu's Controls page; free-camera lines are
        // left out of a match, where C never reaches the free camera.
        const float top=kMargin+(s.camera.empty() ? 34.f : 54.f);
        float ly=top+12;
        std::vector<const PauseMenu::ControlLine*> lines;
        for (const auto& line : PauseMenu::controlLines(s.device)) if (!(s.matchActive && line.freeCameraOnly)) lines.push_back(&line);
        c.chip(kMargin,top,300,16+17.f*lines.size());
        for (const auto* line : lines) {
            c.text(line->key,kMargin+kPad,ly,small,accent);
            c.text(line->action,kMargin+kPad+84,ly,small,white);
            ly+=17;
        }
    }
}
}
