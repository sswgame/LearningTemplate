#include "pch.h"

#include "Editor/Panels/UserSettings/Model/UserSettingsViewModel.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/UserSettings/UserSettingsManager.h"

namespace sw::editor
{
    UserSettingsManager& UserSettingsViewModel::getUserSettings()
    {
        return editor::getSubsystem<UserSettingsManager>();
    }

    const UserSettingsManager* UserSettingsViewModel::findUserSettings()
    {
        return editor::findSubsystem<UserSettingsManager>();
    }
} // namespace sw::editor
