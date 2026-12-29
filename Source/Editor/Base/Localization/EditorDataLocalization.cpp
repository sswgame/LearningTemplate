#include "pch.h"

#include "Editor/Base/Localization/EditorDataLocalization.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

namespace sw::editor
{
    string EditorDataLocalization::localize( string_view source )
    {
        if ( source.empty() )
            return string{};
        const LocalizationSubsystem* const pLocalization = editor::EditorSubsystem::findSubsystem<LocalizationSubsystem>();
        const utf8* const                  pFound        = pLocalization != nullptr ? pLocalization->findStringByText( source ) : nullptr;
        return pFound != nullptr ? string( pFound ) : string( source );
    }

    uint32 EditorDataLocalization::getRevision()
    {
        const LocalizationSubsystem* const pLocalization = editor::EditorSubsystem::findSubsystem<LocalizationSubsystem>();
        return pLocalization != nullptr ? pLocalization->getTextRevision() : 0u;
    }
} // namespace sw::editor
