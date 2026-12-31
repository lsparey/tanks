#include "core/CombatHud.h"
#include "core/PauseMenu.h"
#include "core/HudCanvas.h"
#include "core/TerrainMenuScreen.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
bool close(glm::vec2 a, glm::vec2 b) { return glm::length(a-b)<1e-5f; }

int main() {
    require(close(CombatHud::mapPosition({0,0,0},100),{.5,.5}),"Map origin centered");
    require(close(CombatHud::mapPosition({100,0,-100},100),{1,0}),"North is -Z and east +X");
    require(close(CombatHud::mapPosition({-200,8,-200},100),{0,0}),"Boundary markers clamp");
    require(close(CombatHud::mapPosition({0,0,0},0),{.5,.5}),"Empty boundary is safe");
    require(std::abs(CombatHud::headingDegrees({0,0,-1}))<1e-5f,"North heading");
    require(std::abs(CombatHud::headingDegrees({-1,0,0})-270)<1e-5f,"West heading wraps");
    // Seen from above, what is on the driver's right is clockwise of ahead. A
    // mirrored map fails this whichever way north is chosen.
    for (glm::vec3 ahead : {glm::vec3(0,0,-1),glm::vec3(.6f,0,.8f),glm::vec3(-.8f,0,.6f)}) {
        glm::vec3 right=glm::cross(ahead,glm::vec3(0,1,0));  // as in Camera
        glm::vec2 up=CombatHud::mapDirection(ahead);
        require(close(CombatHud::mapDirection(right),{-up.y,up.x}),"Turning right turns the map marker clockwise");
        require(close(CombatHud::mapPosition(ahead*50.f,100)-glm::vec2(.5f),up*.25f),"Markers and directions agree");
        float turned=CombatHud::headingDegrees(right)-CombatHud::headingDegrees(ahead);
        require(std::abs(std::fmod(turned+360,360.f)-90)<1e-3f,"Turning right raises the heading");
    }

    // Lettering: words are spaced, digits never shift, and nothing is missing.
    require(HudGeometry::textWidth("A A")>HudGeometry::textWidth("AA")+2,"Spaces have width");
    for (char digit='0';digit<='9';++digit)
        require(HudGeometry::textWidth(std::string(1,digit))==HudGeometry::textWidth("0"),"Digits share a width");

    std::vector<Box> targets;
    for (int i=0;i<128;++i) {
        Box b;
        b.position={float(i-64),0,float(i%7)*10};
        b.size=1;
        targets.push_back(b);
    }
    CombatHud::State state;
    state.targets=targets;
    state.boundaryHalfExtent=100;
    state.position={100,0,-100};
    state.help=true;
    state.diagnostics=true;
    state.turretYaw=2.5f;
    state.speed=-3.7f;
    state.gunElevation=glm::radians(-10.f);
    state.forward={1,0,0};
    state.camera="FREE CAMERA";
    // Gun sight on for the resize/clip sweep below, with a live range.
    state.gunSight=true;
    state.rangeMeters=63.4f;
    state.focalLength=1.73f;
    require(std::abs(HudStyle::canvasScale({3840,2160})-3*HudStyle::canvasScale({1280,720}))<1e-4f,
            "The display takes up the same share of a 4K screen");
    HudGeometry hud;
    for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(3440,1440),glm::vec2(3840,2160),glm::vec2(720,1280)}) {
        for (glm::vec4 clip : {glm::vec4(0,0,.5,1),glm::vec4(8,-9,1,1),glm::vec4(0,0,1,-1)}) {
            state.aimClip=clip;
            hud.begin();
            CombatHud::draw(hud,extent,state);
            require(!hud.vertices().empty() && hud.vertices().size()%3==0,"Complete HUD triangles");
            require(hud.missingGlyphs()==0,"The display uses only letters that exist");
            require(hud.vertices().size()<HudGeometry::kMaxVertices,"HUD fits upload capacity");
            for (auto& v:hud.vertices()) {
                require(std::isfinite(v.position.x) && std::isfinite(v.position.y),"Finite resized geometry");
                require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"HUD stays in viewport");
                require(v.color.a>=0 && v.color.a<=1,"Valid blend opacity");
            }
        }
    }
    // The sight is drawn only while gunSight is set (no reticle at all
    // while driving), and the laser marks a target.
    {
        state.aimClip={0,0,.5f,1};
        hud.begin(); CombatHud::draw(hud,{1280,720},state);
        auto withSight=hud.vertices().size();
        state.rangeOnTarget=true;
        hud.begin(); CombatHud::draw(hud,{1280,720},state);
        auto onTarget=hud.vertices().size();
        state.rangeOnTarget=false;
        state.gunSight=false;
        hud.begin(); CombatHud::draw(hud,{1280,720},state);
        require(hud.vertices().size()<withSight,"Driving view draws no reticle");
        require(onTarget!=withSight,"Laser on target changes the sight");
    }

    // The action bar: each slot shows whether it is held and lit, on every kind of controls.
    const CombatHud::State::Item everyItem[]={{PowerUpType::Mortar,2,true},{PowerUpType::IncreasedDamage,2,true},{PowerUpType::LargerSplash,12,true},
        {PowerUpType::ExtraShell,2,true},{PowerUpType::TighterAccuracy,3,true,true},{PowerUpType::MoreFuel,4,true,true}};
    for (auto device : {InputDevice::Keyboard,InputDevice::Xbox}) {
        CombatHud::State bar;
        bar.device=device;
        auto drawn=[&](std::span<const CombatHud::State::Item> items) {
            bar.items=items;
            hud.begin(); CombatHud::draw(hud,{1280,720},bar);
            require(hud.missingGlyphs()==0,"The action bar uses only letters that exist");
            return hud.vertices().size();
        };
        const CombatHud::State::Item off[]={{PowerUpType::Mortar,1},{PowerUpType::IncreasedDamage,1}};
        const CombatHud::State::Item one[]={{PowerUpType::Mortar,1},{PowerUpType::IncreasedDamage,1,true}};
        const CombatHud::State::Item both[]={{PowerUpType::Mortar,1,true},{PowerUpType::IncreasedDamage,1,true}};
        require(drawn({})<drawn(off) && drawn(off)<drawn(one) && drawn(one)<drawn(both),"Each lit slot stands out, any number together");
        require(drawn(both)<drawn(everyItem),"What applies by itself is shown beside them");
    }

    // Ending the turn early, and choosing a power-up after holding ground.
    for (auto device : {InputDevice::Keyboard,InputDevice::Xbox,InputDevice::PlayStation})
        for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(720,1280)}) {
            CombatHud::State turn;
            turn.device=device;
            turn.matchActive=turn.opponentPresent=turn.mustFire=true;
            turn.turnLabel="YOUR TURN";
            turn.items=everyItem;
            turn.hitText="OPPONENT STAYED HIDDEN AND WILL RESUPPLY";
            auto drawn=[&] {
                hud.begin(); CombatHud::draw(hud,extent,turn);
                require(hud.missingGlyphs()==0,"Ending a turn uses only letters that exist");
                for (auto& v : hud.vertices()) require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"And stays on the screen");
                return hud.vertices().size();
            };
            const auto without=drawn();
            turn.endTurn=CombatHud::State::EndTurn{false,true,false,0};
            const auto idle=drawn();
            turn.endTurn->progress=.5f;
            require(without<idle && idle<drawn(),"The hint is there, and fills as the button is held");
            turn.endTurn->resupplied=true;
            require(drawn()>without,"And says when it is too soon for another power-up");
            turn.endTurn.reset();
            turn.mustFire=false;
            const auto playing=drawn();
            for (int focus=0;focus<int(kPowerUpOrder.size());++focus) { turn.supplyFocus=focus; require(drawn()>playing,"Every choice can be marked"); }
        }

    // The mortar's sight, at every size of window.
    {
        std::vector<glm::vec4> inner, outer;
        for (int i=0;i<48;++i) {
            const float a=6.2831853f*i/48;
            inner.push_back({.11f*std::cos(a),.19f*std::sin(a),0,1});
            outer.push_back({.22f*std::cos(a),.38f*std::sin(a),0,1});
        }
        for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(3840,2160),glm::vec2(720,1280)})
            {
                size_t sizes[2];
                for (bool tooClose : {false,true}) {
                    state.mortar=CombatHud::State::MortarSight{{10,0,-20},{0,0,0,1},inner,outer,84,3.3f,5.4f,tooClose};
                    hud.begin(); CombatHud::draw(hud,extent,state);
                    sizes[tooClose]=hud.vertices().size();
                    require(hud.missingGlyphs()==0,"The mortar's sight uses only letters that exist");
                    for (auto& v:hud.vertices()) require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"The mortar's sight stays on the screen");
                }
                require(sizes[0]!=sizes[1],"Being too close to fire is said");
            }
        state.mortar.reset();
    }

    state.help=false;
    state.diagnostics=false;
    state.aimClip={0,0,0,1};
    hud.begin();
    CombatHud::draw(hud,{1280,720},state);
    auto aliveVertices=hud.vertices().size();

    // Turn/health/fuel/shells panel (see PLAN.md's "Turn camera and match
    // HUD"): gated entirely behind matchActive, same pattern as
    // the rest, so free play's HUD must be byte-identical whether or
    // not these fields happen to hold stale values.
    require(!state.matchActive,"matchActive defaults to false");
    std::vector<HudGeometry::Vertex> baselineVertices(hud.vertices().begin(),hud.vertices().end());
    state.matchActive=true;
    state.opponentPresent=true;
    state.turnLabel="OPPONENT'S TURN";
    state.playerCombat={true,2.0f,3.0f,14.0f,20.0f,1,1};
    state.opponentCombat={false,0.0f,3.0f,0.0f,20.0f,0,1};
    // Both a full action bar with every slot lit and the match line at once is the
    // panel's tallest case (regression check for the anchor fix that keeps
    // its bottom edge from pushing past the canvas).
    state.items=everyItem;
    hud.begin();
    CombatHud::draw(hud,{1280,720},state);
    require(hud.missingGlyphs()==0,"The match display uses only letters that exist");
    require(hud.vertices().size()>aliveVertices,"Match panel adds geometry when active");
    for (auto& v:hud.vertices()) {
        require(std::isfinite(v.position.x) && std::isfinite(v.position.y),"Finite match-panel geometry");
        require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Match panel stays in viewport");
    }
    // Match start/over banners (see PLAN.md's "Match flow and deterministic
    // replay"): bigger, separate from turnLabel, shown briefly at match
    // start or persistently once isGameOver() -- same structural checks.
    state.showMatchStartBanner=true;
    hud.begin();
    CombatHud::draw(hud,{1280,720},state);
    require(hud.vertices().size()>aliveVertices,"Match-start banner adds geometry when active");
    for (auto& v:hud.vertices()) {
        require(std::isfinite(v.position.x) && std::isfinite(v.position.y),"Finite match-start banner geometry");
        require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Match-start banner stays in viewport");
    }
    state.showMatchStartBanner=false;
    state.showMatchOverBanner=true;
    state.matchOverText="OPPONENT WINS";
    hud.begin();
    CombatHud::draw(hud,{1280,720},state);
    require(hud.vertices().size()>aliveVertices,"Match-over banner adds geometry when active");
    for (auto& v:hud.vertices()) {
        require(std::isfinite(v.position.x) && std::isfinite(v.position.y),"Finite match-over banner geometry");
        require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Match-over banner stays in viewport");
    }

    state.matchActive=false;
    state.opponentPresent=false;
    state.turnLabel={};
    state.items={};
    state.showMatchStartBanner=false;
    state.showMatchOverBanner=false;
    state.matchOverText={};
    hud.begin();
    CombatHud::draw(hud,{1280,720},state);
    require(hud.vertices().size()==baselineVertices.size(),"Free play vertex count unaffected by match fields");
    for (size_t i=0;i<baselineVertices.size();++i) {
        require(baselineVertices[i].position==hud.vertices()[i].position &&
                baselineVertices[i].color==hud.vertices()[i].color,
                "Free play HUD geometry byte-identical with match fields present but inactive");
    }
    for (auto& b:targets) b.alive=false;
    hud.begin();
    CombatHud::draw(hud,{1280,720},state);
    require(hud.vertices().size()<aliveVertices,"Destroyed targets disappear from map");
    state.targets={};
    state.boundaryHalfExtent=0;
    hud.begin();
    CombatHud::draw(hud,{1280,720},state);
    require(!hud.vertices().empty(),"No-target scene remains usable");
    hud.begin();
    CombatHud::draw(hud,{0,0},state);
    require(hud.vertices().empty(),"Minimized viewport emits no geometry");
    hud.addQuad({0,0},{.1,.1},{1,1,1});
    require(hud.vertices().front().color.a==1,"Existing menu quads remain opaque");

    // The opponent is on the map only once seen, and only an outline where it fired from.
    {
        CombatHud::State seen;
        seen.boundaryHalfExtent=100;
        auto count=[&] {
            hud.begin();
            CombatHud::draw(hud,{1280,720},seen);
            for (auto& v : hud.vertices())
                require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Opponent marker stays in viewport");
            return hud.vertices().size();
        };
        const auto unknown=count();
        seen.opponent=Sighting::Known{{100,0,-100},{1,0,0},true};
        require(count()==unknown+3,"In view, the opponent is a solid arrow");
        seen.opponent->inView=false;
        require(count()>unknown+3,"Where it fired from is an outline");
    }

    // A power-up just collected: every kind, wherever it is, at every size of window.
    for (PowerUpType type : kAllPowerUpTypes)
        for (glm::vec4 at : {glm::vec4(0,.3f,.5f,1),glm::vec4(9,-9,.5f,1),glm::vec4(0,0,.5f,-1)})
            for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(720,1280),glm::vec2(3840,2160)}) {
                CombatHud::State plain, found;
                hud.begin();
                CombatHud::draw(hud,extent,plain);
                const size_t without=hud.vertices().size();
                for (bool named : {false,true}) {
                    found.pickup=CombatHud::State::Pickup{type,at,named};
                    hud.begin();
                    CombatHud::draw(hud,extent,found);
                    require((hud.vertices().size()>without)==(named && at.w>0),"A power-up is named once it is out, and only in front of the camera");
                    require(hud.missingGlyphs()==0,"Its name can be written");
                    for (auto& v : hud.vertices())
                        require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"It stays in the viewport");
                }
            }

    // Out of fuel, the display says what to do about it.
    {
        CombatHud::State stuck;
        stuck.matchActive=true;
        stuck.turnLabel="YOUR TURN";
        hud.begin();
        CombatHud::draw(hud,{1280,720},stuck);
        const size_t before=hud.vertices().size();
        stuck.mustFire=true;
        hud.begin();
        CombatHud::draw(hud,{1280,720},stuck);
        require(hud.vertices().size()>before && hud.missingGlyphs()==0,"Out of fuel, the display says to fire");
        const size_t without=hud.vertices().size();
        stuck.hitText="OPPONENT: SIDE HIT  -33%";
        stuck.tracksHit=true;
        hud.begin();
        CombatHud::draw(hud,{1280,720},stuck);
        require(hud.vertices().size()>without && hud.missingGlyphs()==0,"A hit is announced");
    }

    // Both sides' panels are drawn in a match, one each side.
    {
        CombatHud::State state;
        state.matchActive=true;
        const auto lowerRight=[&] {
            hud.begin(); CombatHud::draw(hud,{1280,720},state);
            return std::count_if(hud.vertices().begin(),hud.vertices().end(),[](const auto& v) { return v.position.x>.5f && v.position.y<-.6f; });
        };
        require(lowerRight()==0,"With no opponent there is no panel for one");
        state.opponentPresent=true;
        require(lowerRight()>100,"The opponent's condition is shown");
    }

    // Whether the other side can see the player's tank is always there to read.
    for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(720,1280)}) {
        CombatHud::State state;
        state.matchActive=true;
        state.playerName="PLAYER 2";
        state.turnLabel="OPPONENT OUT OF SIGHT";
        const auto drawn=[&] {
            hud.begin(); CombatHud::draw(hud,extent,state);
            require(hud.missingGlyphs()==0,"Being seen uses only letters that exist");
            for (auto& v : hud.vertices()) require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"And stays on the screen");
            return hud.vertices().size();
        };
        const auto without=drawn();
        state.playerSeen=true;
        const auto seen=drawn();
        state.playerSeen=false;
        const auto hidden=drawn();
        require(seen>without && hidden>without && seen!=hidden,"Spotted and hidden look different");
    }

    // Every hint also has a controller's wording. The panels here are the widest.
    for (auto device : {InputDevice::Keyboard,InputDevice::Xbox,InputDevice::PlayStation}) {
        CombatHud::State pad;
        pad.device=device;
        pad.help=true;
        pad.mustFire=true;
        pad.playerCombat.shellsRemaining=3;
        pad.items=everyItem;
        for (int stage : {0,1,2}) {  // free play, a match, and its end
            pad.matchActive=stage>0;
            pad.showMatchOverBanner=stage==2;
            pad.matchOverText="OPPONENT WINS";
            pad.scoreText="MEDIUM: 104 WON, 102 LOST";
            pad.hitText="OPPONENT: FRONT HIT  -17%";
            pad.tracksHit=pad.tracksNow=true;
            for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(720,1280)}) {
                hud.begin();
                CombatHud::draw(hud,extent,pad);
                require(hud.missingGlyphs()==0,"Controller hints use only letters that exist");
                for (auto& v : hud.vertices())
                    require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Controller hints stay in viewport");
            }
        }
        for (const auto& line : PauseMenu::controlLines(device))
            require(HudGeometry::textWidth(line.key)*HudStyle::small<84-6,"Button names clear the column beside them");
    }

    // Pause menu: every page draws complete, finite, in-viewport geometry at
    // the smallest and an oversized viewport, its hit rectangles stay inside
    // the logical canvas, and every button is reachable by focus index.
    for (auto page : {PauseMenu::Page::Root,PauseMenu::Page::Options,PauseMenu::Page::Controls,PauseMenu::Page::Graphics,PauseMenu::Page::Sound,PauseMenu::Page::Help,PauseMenu::Page::Credits}) {
        for (int variant=0;variant<6;++variant) {
            const bool match=variant%2;
            PauseMenu::State menu;
            menu.page=page;
            menu.device=InputDevice(variant/2);
            menu.matchActive=match;
            menu.mainMenu=variant%2;
            menu.about={"v12.34.56-123-gabcdef0",!match};
            if (!match) menu.graphics.dlssModes=0x7e;
            menu.graphics.fsrModes=0x3e;
            for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(3440,1440),glm::vec2(3840,2160),glm::vec2(720,1280)}) {
                auto buttons=PauseMenu::layout(extent,menu);
                require(!buttons.empty(),"Every pause menu page has something to activate");
                glm::vec2 canvas=extent/HudStyle::canvasScale(extent);
                for (const auto& b : buttons)
                    require(b.rect.x>=0 && b.rect.y>=0 && b.rect.x+b.rect.w<=canvas.x && b.rect.y+b.rect.h<=canvas.y,
                            "Pause menu buttons stay inside the canvas");
                menu.focus=int(buttons.size())-1;
                menu.hovered=0;
                hud.begin();
                PauseMenu::draw(hud,extent,menu);
                require(!hud.vertices().empty() && hud.vertices().size()%3==0,"Pause menu draws complete triangles");
                require(hud.missingGlyphs()==0,"The pause menu uses only letters that exist");
                require(hud.vertices().size()<HudGeometry::kMaxVertices,"Pause menu fits upload capacity");
                for (auto& v : hud.vertices()) {
                    require(std::isfinite(v.position.x) && std::isfinite(v.position.y),"Finite pause menu geometry");
                    require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Pause menu stays in viewport");
                    require(v.color.a>=0 && v.color.a<=1,"Valid pause menu opacity");
                }
            }
        }
    }
    // The page that offers NVIDIA's files, at every stage. Their licence can be read from end to end,
    // and is never taken as accepted by pressing the same button again.
    {
        using Stage=PauseMenu::DlssOffer::Stage;
        std::string text="A \xe2\x80\x9cquoted\xe2\x80\x9d word, NVIDIA\xe2\x80\x99s \xe2\x84\xa2 & $5; a_b@c.\r\n\n\n\n1.\tNext.\n";
        const auto few=PauseMenu::wrapped(text);
        require(few==std::vector<std::string>{"A \"QUOTED\" WORD, NVIDIA'S (TM) & $5; A_B@C.","","1. NEXT."},"A text is put into letters there are");
        for (int i=0;i<4000;++i) text+="word"+std::to_string(i)+(i%97 ? " " : "\n");
        PauseMenu::State menu;
        menu.page=PauseMenu::Page::Dlss;
        menu.dlss.lines=PauseMenu::wrapped(text);
        menu.dlss.percent=42;
        menu.dlss.why="a_long.dll: GitHub could not be reached (12007), and then a good deal more was said about it than would ever fit on one line";
        std::string all;
        for (const auto& line : menu.dlss.lines) all+=line+" ";
        for (int i=0;i<4000;++i) require(all.find("WORD"+std::to_string(i)+" ")!=std::string::npos,"No word is lost");
        for (auto stage : {Stage::FetchingLicence,Stage::Licence,Stage::Fetching,Stage::Done,Stage::Failed,Stage::Unavailable})
            for (auto extent : {glm::vec2(640,480),glm::vec2(1920,1080),glm::vec2(3840,2160),glm::vec2(720,1280)})
                for (int sheet=0;sheet<(stage==Stage::Licence ? PauseMenu::sheets(menu.dlss) : 1);++sheet) {
                    menu.dlss.stage=stage;
                    menu.dlss.sheet=sheet;
                    menu.dlss.endedBadly=sheet%2;
                    const auto buttons=PauseMenu::layout(extent,menu);
                    const glm::vec2 canvas=extent/HudStyle::canvasScale(extent);
                    const bool accept=std::any_of(buttons.begin(),buttons.end(),[](const auto& b) { return b.item==PauseMenu::ItemDlssAccept; });
                    require(accept==(stage==Stage::Licence) && buttons.front().item!=PauseMenu::ItemDlssAccept && buttons.back().item==PauseMenu::ItemBack,
                            "It can be accepted only where it is shown, and not by chance");
                    for (const auto& b : buttons)
                        require(b.rect.x>=0 && b.rect.y>=0 && b.rect.x+b.rect.w<=canvas.x && b.rect.y+b.rect.h<=canvas.y,"DLSS's buttons stay inside the canvas");
                    hud.begin();
                    PauseMenu::draw(hud,extent,menu);
                    require(hud.missingGlyphs()==0 && hud.vertices().size()<HudGeometry::kMaxVertices,"DLSS's page can be drawn");
                    for (auto& v : hud.vertices())
                        require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"DLSS's page stays in the window");
                }
    }
    // DLSS has a row only where it can be used, and stands in for two others while it is on.
    {
        auto has=[](const PauseMenu::State& menu, PauseMenu::GraphicsRow row) {
            const auto buttons=PauseMenu::layout({1920,1080},menu);
            return std::any_of(buttons.begin(),buttons.end(),[&](const auto& b) { return b.item==PauseMenu::ItemGraphicsRow+int(row); });
        };
        using Row=PauseMenu::GraphicsRow;
        PauseMenu::State menu;
        menu.page=PauseMenu::Page::Graphics;
        menu.graphics.dlss=2;
        require(!has(menu,Row::Dlss) && has(menu,Row::Resolution) && has(menu,Row::AntiAliasing),"Without DLSS the menu is as ever, whatever was saved");
        menu.graphics.dlssModes=0x7e;
        require(has(menu,Row::Dlss) && !has(menu,Row::Resolution) && !has(menu,Row::AntiAliasing),"DLSS replaces what it does itself");
        menu.graphics.dlss=0;
        require(has(menu,Row::Dlss) && has(menu,Row::Resolution) && has(menu,Row::AntiAliasing),"and gives it back when off");
        menu.graphics.dlssModes=0;
        menu.graphics.dlss=2;
        menu.dlss.stage=PauseMenu::DlssOffer::Stage::Offered;
        require(has(menu,Row::Dlss) && has(menu,Row::Resolution) && has(menu,Row::AntiAliasing),"DLSS can be offered before it is there, and changes nothing else");
        menu.dlss.stage=PauseMenu::DlssOffer::Stage::None;
        menu.graphics.fsr=1;
        require(!has(menu,Row::Fsr) && has(menu,Row::Resolution),"FSR is not offered where it cannot be used");
        menu.graphics.fsrModes=0x3e;
        require(has(menu,Row::Fsr) && !has(menu,Row::Resolution) && !has(menu,Row::AntiAliasing),"FSR replaces the same two");
    }
    for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(3840,2160),glm::vec2(720,1280)})
        for (bool dlss : {false,true}) {
            hud.begin();
            Credits::drawSplash(hud,extent,{"v12.34.56-123-gabcdef0",dlss},.5f);
            require(hud.missingGlyphs()==0 && hud.vertices().size()<HudGeometry::kMaxVertices,"The splash screen can be drawn");
            for (auto& v : hud.vertices())
                require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"The splash screen stays in the window");
        }
    // A click on a volume's bar means what is drawn there, all the way to both ends.
    {
        PauseMenu::State menu;
        menu.page=PauseMenu::Page::Sound;
        const auto buttons=PauseMenu::layout({1920,1080},menu);
        require(buttons.size()==size_t(PauseMenu::SoundRow::Count)+1,"The sound page has a row for each setting");
        const auto& row=buttons[1].rect;
        int before=0;
        for (float x=row.x;x<=row.x+row.w;x+=1) {
            const int volume=PauseMenu::volumeAt(row,x);
            require(volume>=before && volume<=100 && volume%PauseMenu::kVolumeStep==0,"Further right is louder");
            before=volume;
        }
        require(PauseMenu::volumeAt(row,row.x)==0 && before==100,"A volume can be turned right down and right up");
    }
    // A new game is the first thing on the main menu; a game offers the way back there instead.
    {
        PauseMenu::State menu;
        const auto paused=PauseMenu::layout({1920,1080},menu);
        menu.mainMenu=true;
        const auto first=PauseMenu::layout({1920,1080},menu);
        auto has=[](const auto& buttons, int item) { return std::any_of(buttons.begin(),buttons.end(),[&](const auto& b) { return b.item==item; }); };
        require(first.front().item==PauseMenu::ItemNewGame && !has(first,PauseMenu::ItemMainMenu),"The main menu begins with a new game");
        require(has(paused,PauseMenu::ItemMainMenu) && !has(paused,PauseMenu::ItemNewGame),"The pause menu goes back to the main menu");
        require(first.back().item==PauseMenu::ItemQuit && paused.back().item==PauseMenu::ItemQuit,"Either can quit");
        // BACK leads to the page and the item each page was opened from.
        using Page=PauseMenu::Page;
        for (bool main : {false,true})
            for (Page page : {Page::Options,Page::Controls,Page::Graphics,Page::Sound,Page::Help,Page::Credits,Page::Dlss}) {
                const auto from=PauseMenu::parentOf(page);
                menu.mainMenu=main;
                menu.page=from.page;
                menu.graphics.dlssModes=0x7e;
                require(has(PauseMenu::layout({1920,1080},menu),from.item),"Every page is reached from the one before it");
            }
    }
    require(PauseMenu::layout({0,0},PauseMenu::State{}).empty(),"Minimized viewport has no pause menu buttons");

    // The menu is drawn over the display into the same buffer, with every panel open.
    for (auto extent : {glm::vec2(3840,2160),glm::vec2(5120,2880),glm::vec2(7680,4320)}) {
        CombatHud::State full;
        full.targets=std::span<const Box>(targets);
        full.boundaryHalfExtent=100;
        full.help=full.diagnostics=full.gunSight=full.rangeOnTarget=true;
        full.aimClip={0,0,0,1};
        full.rangeMeters=1234;
        full.matchActive=full.opponentPresent=full.showMatchOverBanner=true;
        full.turnLabel="OPPONENT'S TURN";
        full.matchOverText="OPPONENT WINS";
        full.items=everyItem;
        for (auto page : {PauseMenu::Page::Root,PauseMenu::Page::Options,PauseMenu::Page::Controls,PauseMenu::Page::Graphics,PauseMenu::Page::Sound,PauseMenu::Page::Help,PauseMenu::Page::Credits}) {
            PauseMenu::State menu;
            menu.page=page;
            hud.begin();
            CombatHud::draw(hud,extent,full);
            PauseMenu::draw(hud,extent,menu);
            require(hud.vertices().size()<HudGeometry::kMaxVertices*7/8,"The display and a menu fit with room to spare on a large screen");
        }
    }

    // A controller reaches every start menu item, and comes back the way it went.
    {
        using namespace TerrainMenuScreen;
        std::vector<int> reached={ItemStart};
        for (size_t i=0;i<reached.size();++i)
            for (int next : {neighbour(reached[i],1),neighbour(reached[i],-1),beside(reached[i],1),beside(reached[i],-1)})
                if (std::find(reached.begin(),reached.end(),next)==reached.end()) reached.push_back(next);
        require(reached.size()==ItemCount,"Every start menu item can be reached");
        require(neighbour(ItemTwoPlayer,1)==ItemMedium && neighbour(ItemMedium,-1)==ItemTwoPlayer,"Down goes to the row below");
        require(neighbour(ItemHard,1)==ItemBack && neighbour(ItemBack,1)==ItemOriginal,"Rows keep their side and wrap");
        require(beside(ItemEasy,1)==ItemMedium && beside(ItemHard,1)==ItemHard,"Sideways stays in the row");
    }

    // Start menu: every state fits the window, and its choices do not overlap.
    for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(720,1280)})
        for (auto device : {InputDevice::Keyboard,InputDevice::Xbox,InputDevice::PlayStation})
            for (int joined=0;joined<3;++joined) {
                TerrainMenuScreen::Join join;
                join.device=device;
                for (int i=0;i<joined;++i) join.joined[size_t(i)]=device==InputDevice::Keyboard ? InputDevice::Xbox : device;
                hud.begin();
                TerrainMenuScreen::drawJoin(hud,extent,join);
                require(hud.missingGlyphs()==0,"Joining uses only letters that exist");
                for (auto& v : hud.vertices()) require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Joining stays on the screen");
            }
    const auto& items=TerrainMenuScreen::controls();
    for (size_t i=0;i<items.size();++i)
        for (size_t j=0;j<i;++j)
            require(items[i].y>=items[j].y+items[j].h || items[i].x>=items[j].x+items[j].w,"Start menu choices are apart");
    for (auto extent : {glm::vec2(640,480),glm::vec2(1280,720),glm::vec2(3440,1440),glm::vec2(3840,2160),glm::vec2(720,1280)}) {
        for (int focus=0;focus<TerrainMenuScreen::ItemCount;++focus) {
            const bool odd=focus%2;
            hud.begin();
            TerrainMenuScreen::draw(hud,extent,{odd,TerrainMenuScreen::ItemFreeroam+focus%3,focus%6,focus%3,odd ? "4294967295" : "",true,odd,focus,focus,InputDevice(focus%3),focus%6});
            require(hud.missingGlyphs()==0,"The start menu uses only letters that exist");
            for (auto& v : hud.vertices())
                require(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f,"Start menu stays in viewport");
        }
    }
}
