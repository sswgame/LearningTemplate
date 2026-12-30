#include "pch.h"

#include "Editor/Base/Localization/EditorDataLocalization.h"

#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"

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

    const utf8* EditorDataLocalization::findEnumTooltip( const EnumInfo* pInfo, int64 value )
    {
        const utf8*   pName   = pInfo != nullptr ? pInfo->getCStringByValue( value ) : nullptr;
        const string& tooltip = EnumNameCache::findEnumValueEditorMetadata( pInfo, value )._tooltip;
        if ( pName == nullptr || tooltip.empty() )
            return "";
        StringBuilder<constant::buffer::kMax256> key;
        key.appendFormat( "%#.%#", LocalizedText::makeEnumKey( pInfo->_name.toString(), pName ), kEnumTooltipSuffix );
        return LocalizedText::find( key.view(), tooltip.c_str() );
    }
} // namespace sw::editor
