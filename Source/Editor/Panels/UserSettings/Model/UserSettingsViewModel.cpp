#include "pch.h"

#include "Editor/Panels/UserSettings/Model/UserSettingsViewModel.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/UserSettings/UserSettingsSubsystem.h"

namespace sw::editor
{
    UserSettingsSubsystem& UserSettingsViewModel::getUserSettings()
    {
        return editor::getSubsystem<UserSettingsSubsystem>();
    }

    const UserSettingsSubsystem* UserSettingsViewModel::findUserSettings()
    {
        return editor::findSubsystem<UserSettingsSubsystem>();
    }
} // namespace sw::editor
