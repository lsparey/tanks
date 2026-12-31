#include "Application.h"
#include "TerrainMenuScreen.h"

#include <algorithm>
#include <charconv>
#include <iostream>
#include <random>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

bool Application::showMenus(GameSetup& setup) {
    if (setup.menu == GameSetup::Menu::Setup && selectTerrain(setup)) return true;
    while (mainMenu())
        if (selectTerrain(setup)) return true;
    return false;
}

bool Application::mainMenu() {
    if (glfwWindowShouldClose(window_)) return false;
    pauseMenu_.mainMenu = true;
    pauseMenu_.page = PauseMenu::Page::Root;
    pauseMenu_.focus = 0;
    newGameChosen_ = false;
    gamepadDevice_.setOwned({-1, -1});  // anyone may use the menu
    // What asked for this menu may still be down, and is not for it.
    glfwPollEvents();
    updateGamepad(0.0f);
    prevMenuEnterDown_ = prevMenuUpDown_ = prevMenuDownDown_ = prevMenuLeftDown_ = prevMenuRightDown_ = prevMenuMouseDown_ = true;
    bool escapeWasDown = true;
    double lastPoll = glfwGetTime();
    std::cout << "Main menu ready\n" << std::flush;
    while (!glfwWindowShouldClose(window_) && !newGameChosen_) {
        glfwPollEvents();
        applyFullScreenRequest();
        rememberDisplay();
        const double pollTime = glfwGetTime();
        updateGamepad(static_cast<float>(pollTime - lastPoll));
        lastPoll = pollTime;
        int width, height;
        glfwGetFramebufferSize(window_, &width, &height);
        if (!width || !height) { glfwWaitEventsTimeout(.05); continue; }
        if (framebufferResized_) {
            recreateSwapchainDependentResources();
            framebufferResized_ = false;
        }
        const bool escape = glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS;
        // There is nothing behind the first page, and leaving the game takes choosing QUIT.
        if (((escape && !escapeWasDown) || gamepad_.pressed(Gamepad::B)) && pauseMenu_.page != PauseMenu::Page::Root)
            activatePauseMenuItem(PauseMenu::ItemBack);
        escapeWasDown = escape;
        updatePauseMenu();
        updateVibration();  // a sample of it, on the page that sets it
        pauseMenu_.graphics = graphicsOptions();
        pauseMenu_.about = about();
        presentOverlay([&] {
            const VkExtent2D extent = swapchain_->extent();
            PauseMenu::draw(*hud_, {extent.width, extent.height}, pauseMenu_);
        });
        glfwWaitEventsTimeout(1.0 / 60.0);
    }
    // Loading comes next, when nothing would stop a motor.
    rumble_ = {};
    updateVibration();
    pauseMenu_.mainMenu = false;
    return newGameChosen_;
}

bool Application::selectTerrain(GameSetup& setup) {
    using namespace TerrainMenuScreen;
    constexpr float width = kWidth, height = kHeight;
    struct Mode { int erosion, passes; };
    constexpr Mode modes[] = {{257, 0}, {257, 1}};  // original, advanced
    constexpr MacroTerrain::Landform forms[] = {
        MacroTerrain::Landform::Mixed, MacroTerrain::Landform::Hills,
        MacroTerrain::Landform::Ridges, MacroTerrain::Landform::Plain,
        MacroTerrain::Landform::Basin, MacroTerrain::Landform::Valley
    };
    // 1v1 Match works on both terrain modes: advanced terrain always
    // computes a second spawn as part of its own navigation result, and
    // legacy terrain now runs its own seed search at load time (see
    // TerrainSelection::selectLegacy) specifically when match mode is
    // requested. Either path fails loudly (an exception during loading) if
    // no second spawn can be found, rather than silently leaving
    // hasOpponent_ false -- see hasOpponent_'s own comment.
    constexpr OpponentAI::Difficulty difficulties[] = {OpponentAI::kEasy, OpponentAI::kMedium, OpponentAI::kHard};
    constexpr int kControlCount = ItemCount;
    const auto& controls = TerrainMenuScreen::controls();
    // Opens on what was played last, or GameSetup's own choices the first time.
    int selected = setup.valleyTerrain ? ItemAdvanced : ItemOriginal, focus = ItemStart;
    int form = int(std::find(std::begin(forms), std::end(forms), setup.landform) - std::begin(forms)) % 6;
    int game = !setup.match ? ItemFreeroam : setup.twoPlayer ? ItemTwoPlayer : ItemMatch;
    int difficultySelected = 1, weather = setup.randomWeather ? int(Weather::Count) : int(setup.weather);
    for (int i = 0; i < 3; ++i) if (std::string_view(difficulties[i].name) == setup.difficulty.name) difficultySelected = i;
    std::string seed = std::to_string(worldSeed_);
    bool selectSeed = false;
    // The key, button or click that asked for this menu may still be down, and is not for it.
    glfwPollEvents();
    bool mouseWasDown = glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    for (int i = GLFW_KEY_SPACE; i <= GLFW_KEY_LAST; ++i) keys[i] = glfwGetKey(window_, i) == GLFW_PRESS;
    gamepadDevice_.setOwned({-1, -1});  // anyone may use the menu
    updateGamepad(0.0f);
    auto key = [&](int code) { return glfwGetKey(window_, code) == GLFW_PRESS && !keys[code]; };
    glfwSetCharCallback(window_, [](GLFWwindow* window, unsigned int c) {
        if (c >= '0' && c <= '9')
            static_cast<Application*>(glfwGetWindowUserPointer(window))->menuTextInput_.push_back(char(c));
    });
    std::cout << "Terrain menu ready\n" << std::flush;
    double lastPoll = glfwGetTime();
    while (!glfwWindowShouldClose(window_)) {
        glfwPollEvents();
        applyFullScreenRequest();
        rememberDisplay();
        if (dlssDownload_) updateDlssOffer();  // it goes on while they choose
        const double pollTime = glfwGetTime();
        updateGamepad(static_cast<float>(pollTime - lastPoll));
        lastPoll = pollTime;
        if (glfwWindowShouldClose(window_)) break;
        int fbWidth, fbHeight;
        glfwGetFramebufferSize(window_, &fbWidth, &fbHeight);
        if (!fbWidth || !fbHeight) { glfwWaitEventsTimeout(.05); continue; }
        if (framebufferResized_) {
            recreateSwapchainDependentResources();
            framebufferResized_ = false;
        }
        if (key(GLFW_KEY_TAB) || key(GLFW_KEY_DOWN) || key(GLFW_KEY_UP)) {
            bool backwards = key(GLFW_KEY_UP) || (key(GLFW_KEY_TAB) &&
                (glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS));
            focus = (focus + (backwards ? kControlCount - 1 : 1)) % kControlCount;
            if (focus == ItemSeed) selectSeed = true;
        }
        const bool padLeft = gamepad_.step(Gamepad::Left), padRight = gamepad_.step(Gamepad::Right);
        if (gamepad_.step(Gamepad::Up) || gamepad_.step(Gamepad::Down)) {
            focus = neighbour(focus, gamepad_.step(Gamepad::Down) ? 1 : -1);
            if (focus == ItemSeed) selectSeed = true;
        }
        if (focus == ItemLandform && selected != 0 && (key(GLFW_KEY_LEFT) || key(GLFW_KEY_RIGHT) || padLeft || padRight))
            form = (form + (key(GLFW_KEY_LEFT) || padLeft ? 5 : 1)) % 6;
        else if (padLeft || padRight)
            focus = beside(focus, padRight ? 1 : -1);
        int windowWidth, windowHeight;
        glfwGetWindowSize(window_, &windowWidth, &windowHeight);
        float scale = std::min(windowWidth / width, windowHeight / height);
        double mx, my;
        glfwGetCursorPos(window_, &mx, &my);
        float x = (float(mx) - (windowWidth - width * scale) * .5f) / scale;
        float y = (float(my) - (windowHeight - height * scale) * .5f) / scale;
        int hovered = -1;
        if (cursorPoints_)
            for (int i = 0; i < kControlCount; ++i) if (controls[i].contains(x, y)) hovered = i;
        bool mouseDown = glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        int activated = -1;
        if (mouseDown && !mouseWasDown && hovered >= 0) {
            focus = activated = hovered;
            if (focus == ItemSeed) selectSeed = true;
        }
        if ((!altHeld() && (key(GLFW_KEY_ENTER) || key(GLFW_KEY_KP_ENTER))) || gamepad_.pressed(Gamepad::A)) activated = focus;
        if (activated == ItemOriginal || activated == ItemAdvanced) selected = activated;
        if (activated == ItemLandform && selected != 0) form = (form + 1) % 6;
        if (activated == ItemRandom) { seed = std::to_string(std::random_device{}()); selectSeed = false; }
        if (activated >= ItemClear && activated <= ItemAnyWeather) weather = activated - ItemClear;
        if (activated >= ItemFreeroam && activated <= ItemTwoPlayer) game = activated;
        if (activated >= ItemEasy && activated <= ItemHard && game == ItemMatch) difficultySelected = activated - ItemEasy;
        if (focus == ItemSeed) {
            if (key(GLFW_KEY_A) && (glfwGetKey(window_, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
                                   glfwGetKey(window_, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS)) selectSeed = true;
            if (key(GLFW_KEY_BACKSPACE) || key(GLFW_KEY_DELETE)) {
                if (selectSeed) seed.clear();
                else if (!seed.empty()) seed.pop_back();
                selectSeed = false;
            }
            for (char c : menuTextInput_) {
                if (selectSeed) { seed.clear(); selectSeed = false; }
                if (seed.size() < 10) seed.push_back(c);
            }
        }
        menuTextInput_.clear();
        uint32_t parsedSeed = 0;
        auto parsed = std::from_chars(seed.data(), seed.data() + seed.size(), parsedSeed);
        bool validSeed = parsed.ec == std::errc{} && parsed.ptr == seed.data() + seed.size();
        const auto keepChoices = [&] {
            setup.valleyTerrain = selected != 0;
            setup.terrainResolution = modes[selected].erosion;
            setup.refinementPasses = modes[selected].passes;
            setup.landform = forms[form];
            if (validSeed) setup.seed = worldSeed_ = parsedSeed;
            setup.randomWeather = weather == Weather::Count;
            if (!setup.randomWeather) setup.weather = Weather::Kind(weather);
            setup.match = game != ItemFreeroam;
            setup.twoPlayer = game == ItemTwoPlayer;
            setup.difficulty = difficulties[difficultySelected];
        };
        if (activated == ItemBack || key(GLFW_KEY_ESCAPE) || gamepad_.pressed(Gamepad::B)) {
            keepChoices();  // for when they come here again
            break;
        }
        if (activated == ItemStart && validSeed && game == ItemTwoPlayer && !chooseControllers(gamepad_.pressed(Gamepad::A))) {
            // Back here. What was pressed there is not also for this menu.
            for (int i = GLFW_KEY_SPACE; i <= GLFW_KEY_LAST; ++i) keys[i] = glfwGetKey(window_, i) == GLFW_PRESS;
            lastPoll = glfwGetTime();
            mouseWasDown = true;
            continue;
        }
        if (activated == ItemStart && validSeed) {
            keepChoices();
            glfwSetCharCallback(window_, nullptr);
            return true;
        }
        // Snapshot before presenting: presentation pumps events too, so keys
        // arriving there must remain available to process on the next iteration.
        for (int i : {GLFW_KEY_ESCAPE, GLFW_KEY_TAB, GLFW_KEY_UP, GLFW_KEY_DOWN,
                      GLFW_KEY_LEFT, GLFW_KEY_RIGHT, GLFW_KEY_ENTER, GLFW_KEY_KP_ENTER,
                      GLFW_KEY_A, GLFW_KEY_BACKSPACE, GLFW_KEY_DELETE})
            keys[i] = glfwGetKey(window_, i) == GLFW_PRESS;
        mouseWasDown = mouseDown;
        presentOverlay([&] {
            auto extent = swapchain_->extent();
            darkenBackdrop();
            TerrainMenuScreen::draw(*hud_, {extent.width, extent.height},
                                    {selected != 0, game, form, difficultySelected, seed, selectSeed,
                                     validSeed, focus, hovered, inputDevice_, weather});
        });
        glfwWaitEventsTimeout(1.0 / 30.0);
    }
    glfwSetCharCallback(window_, nullptr);
    return false;
}

bool Application::chooseControllers(bool startedWithController) {
    gamepadDevice_.setOwned({-1, -1});
    if (gamepadDevice_.connected() < 2) return true;  // they share what there is
    ControllerJoin join;
    if (startedWithController) join.joined[0] = gamepadDevice_.slot();
    std::array<bool, GamepadPicker::kSlots> selectWasDown{}, select{};
    for (int i = 0; i < GamepadPicker::kSlots; ++i) selectWasDown[i] = gamepadDevice_.down(i, Gamepad::A);
    bool enterWasDown = true, escapeWasDown = true;
    double lastPoll = glfwGetTime();
    float joinedSeconds = 0.0f;
    while (!glfwWindowShouldClose(window_)) {
        glfwPollEvents();
        applyFullScreenRequest();
        const double pollTime = glfwGetTime();
        const float elapsed = static_cast<float>(pollTime - lastPoll);
        updateGamepad(elapsed);
        lastPoll = pollTime;
        const bool enter = !altHeld() && (glfwGetKey(window_, GLFW_KEY_ENTER) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_KP_ENTER) == GLFW_PRESS);
        const bool escape = glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS;
        if ((escape && !escapeWasDown) || gamepad_.pressed(Gamepad::B)) return false;
        if ((enter && !enterWasDown) || gamepad_.pressed(Gamepad::X)) return true;  // sharing after all
        enterWasDown = enter;
        escapeWasDown = escape;
        const bool focused = glfwGetWindowAttrib(window_, GLFW_FOCUSED);
        for (int i = 0; i < GamepadPicker::kSlots; ++i) {
            const bool down = gamepadDevice_.down(i, Gamepad::A);
            select[i] = focused && down && !selectWasDown[i];
            selectWasDown[i] = down;
        }
        join.update(gamepadDevice_.pads(), select);
        // Long enough to see that both are in.
        constexpr float kShowSeconds = 0.7f;
        joinedSeconds = join.complete() ? joinedSeconds + elapsed : 0.0f;
        if (joinedSeconds > kShowSeconds) {
            gamepadDevice_.setOwned(join.joined);
            return true;
        }
        int fbWidth, fbHeight;
        glfwGetFramebufferSize(window_, &fbWidth, &fbHeight);
        if (!fbWidth || !fbHeight) { glfwWaitEventsTimeout(.05); continue; }
        if (framebufferResized_) {
            recreateSwapchainDependentResources();
            framebufferResized_ = false;
        }
        TerrainMenuScreen::Join state;
        state.device = inputDevice_;
        for (size_t i = 0; i < 2; ++i)
            if (join.joined[i] >= 0) state.joined[i] = GamepadDevice::isPlayStation(join.joined[i]) ? InputDevice::PlayStation : InputDevice::Xbox;
        presentOverlay([&] {
            auto extent = swapchain_->extent();
            darkenBackdrop();
            TerrainMenuScreen::drawJoin(*hud_, {extent.width, extent.height}, state);
        });
        glfwWaitEventsTimeout(1.0 / 30.0);
    }
    return false;
}
