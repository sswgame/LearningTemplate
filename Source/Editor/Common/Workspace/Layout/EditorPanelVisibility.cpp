#include "pch.h"

#include "Editor/Common/Workspace/Layout/EditorPanelVisibility.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    bool EditorPanelVisibility::saveToFile( const AbsolutePath& absPath ) const
    {
        return JSONSerializer::saveToFile( absPath, this, *StaticType() );
    }

    ReadResult EditorPanelVisibility::loadFromFile( const AbsolutePath& absPath )
    {
        return ConfigSubsystem::readConfigFile( *this, absPath ); // 새 값에 읽어 옮긴다 — 지면 지금 표가 그대로다
    }

    bool EditorPanelVisibility::findOpen( string_view panelID, bool& outbOpen ) const
    {
        const auto iter = _mapOpen.find( panelID );
        if ( iter == _mapOpen.end() )
            return false;
        outbOpen = iter->second;
        return true;
    }
} // namespace sw::editor
