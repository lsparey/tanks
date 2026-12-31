// Standalone SVG of the same CPU geometry used in game; illustrative state.
#include "core/CombatHud.h"
#include "core/LoadingScreen.h"
#include "core/PauseMenu.h"
#include "core/TerrainMenuScreen.h"
#include "scene/Weather.h"
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

int main(int argc,char** argv) {
    if (argc<2) { std::cerr<<"Usage: hud_preview output.svg [width height] [help] [start|over|menu|main-menu|options|main-options|controls|graphics|help-page|sound|credits|dlss|dlss-licence|dlss-download|dlss-done|dlss-failed|fsr|splash|loading|new-game|join|sight|on-target|mortar|too-close|free|out-of-sight|supply|hold|end|-] [xbox|playstation]\n"; return 1; }
    float width=argc>2 ? std::stof(argv[2]) : 1280;
    float height=argc>3 ? std::stof(argv[3]) : 720;
    if (width<=0 || height<=0) return 1;
    std::vector<Box> boxes;
    for (int i=0;i<12;++i) {
        Box b;
        b.position={float(i%4)*38-60,0,float(i/4)*44-70};
        b.alive=i>3;
        b.size=1;
        boxes.push_back(b);
    }
    CombatHud::State state;
    state.targets=boxes;
    state.boundaryHalfExtent=100;
    state.speed=4.2f;
    state.turretYaw=.4f;
    state.gunElevation=.07f;
    state.forward={.5f,0,-.87f};
    state.aimDirection={.12f,.07f,-.99f};
    state.aimClip={0,.1f,0,1};
    state.gunSight=false;
    state.rangeMeters=47;
    state.focalLength=1.73f;  // ~60 degree vertical FOV
    state.fps=60;
    state.gpuMs=7.3f;
    state.help=argc>4 && std::string(argv[4])=="help";
    state.diagnostics=state.help;
    // Illustrative --match state (see PLAN.md's "Turn camera and match
    // HUD") so this preview also covers the turn/health/fuel/shells panel.
    state.matchActive=true;
    state.opponentPresent=true;
    state.turnLabel="OPPONENT'S TURN";
    state.playerCombat={true,2.0f,3.0f,14.0f,20.0f,1,1};
    state.opponentCombat={true,3.0f,3.0f,20.0f,20.0f,1,1};
    std::string banner=argc>5 ? argv[5] : "";
    const bool lobbing=banner=="mortar" || banner=="too-close";
    std::vector<CombatHud::State::Item> items{{PowerUpType::Mortar,1,lobbing},{PowerUpType::IncreasedDamage,1,lobbing || banner=="sight"},{PowerUpType::LargerSplash,2,lobbing},
        {PowerUpType::ExtraShell,1,lobbing},{PowerUpType::TighterAccuracy,2,true,true},{PowerUpType::MoreFuel,1,true,true}};
    if (banner=="out-of-sight") items={{PowerUpType::Mortar},{PowerUpType::IncreasedDamage},{PowerUpType::LargerSplash,1}};
    if (banner=="start") state.showMatchStartBanner=true;
    if (banner=="over") { state.showMatchOverBanner=true; state.matchOverText="YOU WIN"; }
    if (banner=="start" || banner=="over") state.scoreText="MEDIUM: 4 WON, 2 LOST";
    if (banner=="hit") { state.hitText="OPPONENT: SIDE HIT  -33%"; state.tracksHit=true; }
    state.opponent=Sighting::Known{{42,0,-38},{-.6f,0,.8f},true};
    if (banner=="out-of-sight") state.opponent.reset();
    if (banner=="sight" || banner=="on-target") { state.gunSight=true; state.rangeOnTarget=banner=="on-target"; }
    std::vector<glm::vec4> inner,outer;
    for (int i=0;i<48;++i) {
        const float a=i*6.2831853f/48;
        inner.push_back({.11f*std::cos(a),.05f+.19f*std::sin(a),0,1});
        outer.push_back({.22f*std::cos(a),.05f+.38f*std::sin(a),0,1});
    }
    if (banner=="mortar" || banner=="too-close") {
        state.mortar=CombatHud::State::MortarSight{{30,0,-30},{0,.05f,0,1},inner,outer,84,3.3f,4.0f,banner=="too-close"};
        state.opponent.reset();
    }
    if (banner=="free") { state.matchActive=false; state.opponent.reset(); items.resize(1); state.camera="FREE CAMERA"; }
    const std::string pad=argc>6 ? argv[6] : "";
    const InputDevice device=pad=="xbox" ? InputDevice::Xbox : pad=="playstation" ? InputDevice::PlayStation : InputDevice::Keyboard;
    state.device=device;
    if (banner=="supply") { state.supplyFocus=1; state.turnLabel="YOUR TURN"; }
    if (banner=="hold" || banner=="end") { state.endTurn=CombatHud::State::EndTurn{banner=="hold",banner=="end",false,.4f}; state.turnLabel="YOUR TURN"; state.mustFire=banner=="end"; state.hitText="OPPONENT STAYED HIDDEN AND WILL RESUPPLY"; }
    state.playerSeen=banner!="hold" && banner!="supply" && banner!="out-of-sight";
    state.items=items;
    HudGeometry hud;
    const Credits::About about{"v1.2.3",pad=="dlss"};
    if (banner=="splash") {
        hud.begin();
        Credits::drawSplash(hud,{width,height},about,0);
    } else if (banner=="loading") {
        LoadingScreen loading;
        loading.start(true,"ADVANCED TERRAIN - RIDGES - SEED 7331 - 1V1 MATCH");
        loading.update(LoadingScreen::Stage::Tanks,0,"",.6);
        loading.update(LoadingScreen::Stage::Terrain,.43f,"SIMULATING RAIN WEARING THE LAND AWAY",.9);
        loading.update(LoadingScreen::Stage::Terrain,.43f,"SIMULATING RAIN WEARING THE LAND AWAY",5.2);
        loading.draw(hud,{width,height});
    } else if (banner=="join") {
        TerrainMenuScreen::Join join;
        join.device=device;
        join.joined[0]=InputDevice::Xbox;
        hud.begin();
        TerrainMenuScreen::drawJoin(hud,{width,height},join);
    } else if (banner=="new-game") {
        TerrainMenuScreen::State start;
        start.seed="7331";
        start.weather=Weather::Count;
        start.device=device;
        TerrainMenuScreen::draw(hud,{width,height},start);
    } else if (banner=="main-menu" || banner=="main-options") hud.begin();
    else CombatHud::draw(hud,{width,height},state);
    // Pause menu pages overlay the HUD exactly as in game.
    PauseMenu::State menu;
    menu.matchActive=true;
    menu.device=device;
    menu.hovered=1;
    menu.about=about;
    bool showMenu=true;
    if (banner=="menu") menu.page=PauseMenu::Page::Root;
    else if (banner=="main-menu") menu.mainMenu=true;
    else if (banner=="options" || banner=="main-options") { menu.page=PauseMenu::Page::Options; menu.mainMenu=banner=="main-options"; }
    else if (banner=="controls") menu.page=PauseMenu::Page::Controls;
    else if (banner=="graphics") menu.page=PauseMenu::Page::Graphics;
    else if (banner=="sound") { menu.page=PauseMenu::Page::Sound; menu.graphics.masterVolume=70; menu.graphics.engineVolume=40; }
    else if (banner=="credits") menu.page=PauseMenu::Page::Credits;
    else if (banner=="dlss") { menu.page=PauseMenu::Page::Graphics; menu.graphics.dlss=2; menu.graphics.dlssModes=0x7e; }
    else if (banner.starts_with("dlss-")) {
        using Stage=PauseMenu::DlssOffer::Stage;
        menu.page=PauseMenu::Page::Dlss;
        menu.hovered=-1;
        menu.dlss.percent=42;
        menu.dlss.why="nvngx_dlss.dll: GitHub could not be reached (12007)";
        menu.dlss.stage=banner=="dlss-licence" ? Stage::Licence : banner=="dlss-download" ? Stage::Fetching : banner=="dlss-done" ? Stage::Done : Stage::Failed;
        // The licence is not here to be shown, so a file of any words can be given in its place.
        std::ifstream words(argc>7 ? argv[7] : "");
        menu.dlss.lines=PauseMenu::wrapped(std::string(std::istreambuf_iterator<char>(words),{}));
    }
    else if (banner=="fsr") { menu.page=PauseMenu::Page::Graphics; menu.graphics.fsr=1; menu.graphics.fsrModes=0x3e; menu.graphics.dlssModes=0x7e; }
    else if (banner=="help-page") menu.page=PauseMenu::Page::Help;
    else showMenu=false;
    if (showMenu) PauseMenu::draw(hud,{width,height},menu);
    std::ofstream out(argv[1]);
    out<<"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\""<<width<<"\" height=\""<<height<<"\">\n"
       <<"<rect width=\"100%\" height=\"100%\" fill=\"#47564c\"/>\n";
    const auto& vertices=hud.vertices();
    for (size_t i=0;i<vertices.size();i+=3) {
        auto color=vertices[i].color;
        out<<"<polygon fill=\"rgb("<<int(color.r*255)<<","<<int(color.g*255)<<","<<int(color.b*255)
           <<")\" fill-opacity=\""<<color.a<<"\" points=\"";
        for (int j=0;j<3;++j) {
            auto p=vertices[i+j].position;
            out<<(p.x+1)*width/2<<","<<(1-p.y)*height/2<<" ";
        }
        out<<"\"/>\n";
    }
    out<<"</svg>\n";
    return out ? 0 : 1;
}
