#include "net/minecraft/src/UiStrings.h"
#include "LegacyHelpOptions.h"

#include "LegacyGuiButton.h"
#include "LegacyControlsScreen.h"
#include "LegacyControllerLayoutScreen.h"
#include "platform/PlatformConfig.h"
#include "LegacyHeritageOptions.h"
#include "LegacyLanguageOptions.h"
#include "LegacyMainMenuLayout.h"
#include "LegacyVideoOptions.h"
#include "LegacyViewOptions.h"
#include "net/minecraft/src/GameSettings.h"
#include "net/minecraft/src/GuiPlayerSettings.h"
#include "net/minecraft/src/Minecraft.h"
#if PLATFORM_PSP
#include "net/minecraft/src/StringTranslate.h"
namespace
{
std::string pspAudioVideoLabel()
{
    StringTranslate *tr = StringTranslate::getInstance();
    const std::string lang = tr != nullptr ? tr->getCurrentLanguage() : "";
    if (lang.rfind("es_", 0) == 0) return "Configuraci\xC3\xB3n Audio/Video...";
    if (lang.rfind("pt_", 0) == 0) return "Configura\xC3\xA7\xC3\xB5" "es de \xC3\x81udio/V\xC3\xAD" "deo...";
    if (lang.rfind("fr_", 0) == 0) return "Param\xC3\xA8tres Audio/Vid\xC3\xA9o...";
    if (lang.rfind("de_", 0) == 0) return "Audio-/Videoeinstellungen...";
    if (lang.rfind("it_", 0) == 0) return "Impostazioni Audio/Video...";
    return "Audio/Video Settings...";
}
}
#endif

namespace
{
enum LegacyHelpButtonId
{
    BUTTON_VIDEO = 100,
    BUTTON_CONTROLS = 101,
    BUTTON_PLAYER_SETTINGS = 102,
    BUTTON_LANGUAGE = 103,
    BUTTON_HERITAGE = 104,
    BUTTON_VIEW = 105,
    BUTTON_BACK = 200
};

constexpr int_t LEGACY_HELP_BUTTON_COUNT = 7;
}

LegacyHelpOptions::LegacyHelpOptions(GuiScreen *parent, GameSettings *settingsValue,
    LegacyOptionsBackgroundMode backgroundModeValue)
    : LegacyOptionsScreen(parent, settingsValue, backgroundModeValue)
{
}

void LegacyHelpOptions::initGui()
{
    configureLegacyLayout(LEGACY_HELP_BUTTON_COUNT, false);
    const LegacyMainMenuLayout layout = legacyMainMenuLayout(width, height, LEGACY_HELP_BUTTON_COUNT);
    const int_t stride = layout.buttonHeight + layout.buttonSpacing;
    const std::string labels[] = {
#if PLATFORM_PSP
        pspAudioVideoLabel(),
        uiText("OptiCraft Options"),
        uiText("Controls"),
        uiText("Player Settings"),
        uiText("Language"),
        uiText("Camera & View"),
        uiText("Back")
#else
        uiText("Video"),
        uiText("Controls"),
        uiText("Player Settings"),
        uiText("Language"),
        uiText("OptiCraft Options"),
        uiText("Camera & View"),
        uiText("Back")
#endif
    };
    const int_t ids[] = {
#if PLATFORM_PSP
        BUTTON_VIDEO,
        BUTTON_HERITAGE,
        BUTTON_CONTROLS,
        BUTTON_PLAYER_SETTINGS,
        BUTTON_LANGUAGE,
        BUTTON_VIEW,
        BUTTON_BACK
#else
        BUTTON_VIDEO,
        BUTTON_CONTROLS,
        BUTTON_PLAYER_SETTINGS,
        BUTTON_LANGUAGE,
        BUTTON_HERITAGE,
        BUTTON_VIEW,
        BUTTON_BACK
#endif
    };

    for (int_t i = 0; i < LEGACY_HELP_BUTTON_COUNT; ++i)
    {
        controlList.push_back(new LegacyGuiButton(ids[i], layout.buttonX,
            layout.firstButtonY + i * stride, layout.buttonWidth, layout.buttonHeight, labels[i]));
    }
}

void LegacyHelpOptions::actionPerformed(GuiButton *button)
{
    if (button == nullptr || !button->enabled)
        return;

    settings->saveOptions();
    switch (button->id)
    {
    case BUTTON_VIDEO:
        mc->displayGuiScreen(new LegacyVideoOptions(this, settings, backgroundMode));
        return;
    case BUTTON_CONTROLS:
#if PLATFORM_PS2
        mc->displayGuiScreen(new LegacyControllerLayoutScreen(this, settings, backgroundMode));
#else
        mc->displayGuiScreen(new LegacyControlsScreen(this, settings, backgroundMode));
#endif
        return;
    case BUTTON_PLAYER_SETTINGS:
        mc->displayGuiScreen(new GuiPlayerSettings(this, settings));
        return;
    case BUTTON_LANGUAGE:
        mc->displayGuiScreen(new LegacyLanguageOptions(this, settings, backgroundMode));
        return;
    case BUTTON_HERITAGE:
        mc->displayGuiScreen(new LegacyHeritageOptions(this, settings, backgroundMode));
        return;
    case BUTTON_VIEW:
        mc->displayGuiScreen(new LegacyViewOptions(this, settings, backgroundMode));
        return;
    case BUTTON_BACK:
        returnToParent();
        return;
    default:
        return;
    }
}

void LegacyHelpOptions::drawScreen(int_t mouseX, int_t mouseY, float_t partialTick)
{
    drawLegacyBackground(partialTick);
    updateLegacyPointerHover(mouseX, mouseY);
    GuiScreen::drawScreen(mouseX, mouseY, partialTick);
}
