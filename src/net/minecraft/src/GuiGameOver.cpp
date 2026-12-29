#include "net/minecraft/src/UiStrings.h"
#include "GuiGameOver.h"
#include "GuiButton.h"
#include "GuiMainMenu.h"
#include "FontRenderer.h"
#include "Minecraft.h"
#include "EntityPlayerSP.h"
#include "World.h"
#include "WorldInfo.h"
#include "ISaveHandler.h"
#include "ISaveFormat.h"
#include "StatCollector.h"
#include "platform/RenderAPI.h"
#include "platform/PlatformConfig.h"
#if PLATFORM_PSP
#include "platform/Input.h"
#include "SoundManager.h"
#endif
#include <string>

GuiGameOver::GuiGameOver() :
    cooldownTimer(0)
#if PLATFORM_PSP
    , pspSelectedIndex(0)
    , pspActionReleaseLatch(true)
#endif
{
}

void GuiGameOver::initGui()
{
    controlList.clear();
    cooldownTimer = 0;

    const bool hardcore = mc->theWorld != nullptr && mc->theWorld->getWorldInfo() != nullptr &&
                          mc->theWorld->getWorldInfo()->isHardcoreModeEnabled();
    if (hardcore)
    {
        controlList.push_back(new GuiButton(1, width / 2 - 100, height / 4 + 96,
                                            StatCollector::translateToLocal("deathScreen.deleteWorld")));
    }
    else
    {
        controlList.push_back(new GuiButton(1, width / 2 - 100, height / 4 + 72,
                                            StatCollector::translateToLocal("deathScreen.respawn")));
        controlList.push_back(new GuiButton(2, width / 2 - 100, height / 4 + 96,
                                            StatCollector::translateToLocal("deathScreen.titleScreen")));
        if (mc->session == nullptr && controlList.size() > 1)
            controlList[1]->enabled = false;
    }

    for (GuiButton *button : controlList)
        button->enabled = false;
#if PLATFORM_PSP
    pspSelectedIndex = 0;
    pspActionReleaseLatch = true;
    syncPspSelection();
#endif
}

void GuiGameOver::keyTyped(char_t c, int_t i)
{
}

void GuiGameOver::actionPerformed(GuiButton *guibutton)
{
    if (guibutton == nullptr || !guibutton->enabled)
        return;

    switch (guibutton->id)
    {
        case 1:
        {
            const bool hardcore = mc->theWorld != nullptr && mc->theWorld->getWorldInfo() != nullptr &&
                                  mc->theWorld->getWorldInfo()->isHardcoreModeEnabled();
            if (hardcore)
            {
                ISaveHandler *saveHandler = mc->theWorld->getSaveHandler();
                const std::string saveDirectoryName = saveHandler != nullptr ? saveHandler->getSaveDirectoryName() : std::string();
                mc->changeWorld2(nullptr, uiText("Deleting world"));

                ISaveFormat *saveFormat = mc->getSaveLoader();
                if (saveFormat != nullptr && !saveDirectoryName.empty())
                {
                    saveFormat->flushCache();
                    saveFormat->deleteWorldDirectory(saveDirectoryName);
                }
                mc->displayGuiScreen(new GuiMainMenu());
            }
            else if (mc->thePlayer != nullptr)
            {
                mc->thePlayer->respawnPlayer();
                mc->displayGuiScreen(nullptr);
            }
            break;
        }

        case 2:
            if (mc->isMultiplayerWorld() && mc->theWorld != nullptr)
                mc->theWorld->sendQuittingDisconnectingPacket();
            mc->changeWorld1(nullptr);
            mc->displayGuiScreen(new GuiMainMenu());
            break;
    }
}

void GuiGameOver::drawScreen(int_t i, int_t j, float_t f)
{
    drawGradientRect(0, 0, width, height, 0x60500000, 0xa0803030);
    renderPushMatrix();
    renderScale(2.0f, 2.0f, 2.0f);

    const bool hardcore = mc->theWorld != nullptr && mc->theWorld->getWorldInfo() != nullptr &&
                          mc->theWorld->getWorldInfo()->isHardcoreModeEnabled();
    const std::string title = StatCollector::translateToLocal(hardcore ? "deathScreen.title.hardcore" : "deathScreen.title");
    drawCenteredString(fontRenderer, title, width / 2 / 2, 30, 0xffffff);
    renderPopMatrix();

    if (hardcore)
        drawCenteredString(fontRenderer, StatCollector::translateToLocal("deathScreen.hardcoreInfo"), width / 2, 144, 0xffffff);

    drawCenteredString(fontRenderer,
                       StatCollector::translateToLocal("deathScreen.score") + ": §e" + std::to_string(mc->thePlayer->getScore()),
                       width / 2, 100, 0xffffff);
    GuiScreen::drawScreen(i, j, f);
}

bool GuiGameOver::doesGuiPauseGame()
{
    return false;
}

void GuiGameOver::updateScreen()
{
    GuiScreen::updateScreen();
    ++cooldownTimer;
    if (cooldownTimer == 20)
    {
        for (GuiButton *button : controlList)
            button->enabled = true;
#if PLATFORM_PSP
        syncPspSelection();
#endif
    }
}

#if PLATFORM_PSP
void GuiGameOver::syncPspSelection()
{
    const int_t count = static_cast<int_t>(controlList.size());
    if (count <= 0)
        return;
    if (pspSelectedIndex < 0 || pspSelectedIndex >= count)
        pspSelectedIndex = 0;
    for (int_t idx = 0; idx < count; ++idx)
    {
        if (controlList[idx] != nullptr)
            controlList[idx]->setKeyboardSelected(idx == pspSelectedIndex);
    }
}

void GuiGameOver::handleSpecializedMenuInput()
{
    const PlatformTextInputSnapshot pad = platformTextInputSnapshot(platformMenuPad());
    std::uint32_t pressed = pad.pressed;
    if (pspActionReleaseLatch)
    {
        pressed &= ~PLATFORM_TEXT_TYPE;
        if ((pad.held & PLATFORM_TEXT_TYPE) == 0)
            pspActionReleaseLatch = false;
    }

    const int_t count = static_cast<int_t>(controlList.size());
    if (count <= 0)
        return;

    int_t dir = 0;
    if ((pressed & PLATFORM_TEXT_UP) != 0) dir = -1;
    else if ((pressed & PLATFORM_TEXT_DOWN) != 0) dir = 1;
    if (dir != 0)
    {
        int_t next = pspSelectedIndex;
        for (int_t step = 0; step < count; ++step)
        {
            next = (next + dir + count) % count;
            if (controlList[next] != nullptr && controlList[next]->enabled2)
                break;
        }
        if (next != pspSelectedIndex)
        {
            pspSelectedIndex = next;
            syncPspSelection();
            if (mc != nullptr && mc->sndManager != nullptr)
                mc->sndManager->playSoundFX("random.focus", 1.0f, 1.0f);
        }
        return;
    }

    if (cooldownTimer >= 20 && (pressed & (PLATFORM_TEXT_TYPE | PLATFORM_TEXT_ENTER)) != 0)
    {
        GuiButton *btn = controlList[pspSelectedIndex];
        if (btn != nullptr && btn->enabled)
        {
            if (mc != nullptr && mc->sndManager != nullptr)
                mc->sndManager->playSoundFX("random.action", 1.0f, 1.0f);
            actionPerformed(btn);
        }
    }
}
#endif
