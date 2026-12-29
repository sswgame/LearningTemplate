#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    EditorNetPlaySessionSubsystem::PresetStore::PresetStore()
        : _file{}
        , _filePath{}
    {
    }

    EditorUserFileResult EditorNetPlaySessionSubsystem::PresetStore::load( const AbsolutePath& filePath )
    {
        _filePath = filePath;
        _file     = EditorNetPlayPresetFile{};
        if ( FileUtil::isRegularFile( filePath ) == false )
            return EditorUserFileResult::Missing;

        // 따로 읽고 맞을 때만 들인다 — 깨진 파일의 앞부분 값이 섞이면 어느 것이 사용자가 저장한 값인지 아무도 모른다.
        string                  jsonText;
        EditorNetPlayPresetFile loaded{};
        const bool              bRead      = FileUtil::readTextFile( filePath, jsonText ).has_value() && ConfigSubsystem::readConfigJSON( loaded, jsonText, _filePath.c_str() );
        const expected<void>    consistent = bRead ? validateConsistent( loaded ) : expected<void>( unexpected( Error{ Error::Type::InvalidArgument, "not a preset file - see the errors above" } ) );
        if ( consistent.has_value() )
        {
            _file = std::move( loaded );
            return EditorUserFileResult::Loaded;
        }
        // 깨진 사용자 파일은 치우고 새로 쓴다. 치우지 못했으면 경로를 비워 뒤이은 commitFile 이 그 파일을 덮지 못하게 한다.
        if ( EditorUserFile::quarantineCorruptFile( filePath, StringUtil::toString( consistent.error() ) ) == false )
        {
            _filePath = AbsolutePath{};
            return EditorUserFileResult::Failed;
        }
        (void)commitFile( EditorNetPlayPresetFile{} ); // 실패는 commitFile 이 오류로 남긴다
        return EditorUserFileResult::Recovered;
    }

    bool EditorNetPlaySessionSubsystem::PresetStore::savePreset( string_view name, const EditorNetPlayParams& playParams )
    {
        if ( name.empty() )
        {
            SW_LOG_ERROR_ID( "NetPlayPresets.MultiplayerPresetNeedsName", "A multiplayer preset needs a name" );
            return false;
        }
        const optional<uint32>  presetIndex = findPresetIndex( name );
        EditorNetPlayPresetFile changed     = _file;
        if ( presetIndex.has_value() == false )
            changed._listPreset.push_back( EditorNetPlayPreset{ string( name ), playParams } );
        else
            changed._listPreset[*presetIndex]._settings = playParams;
        changed._selectedPresetName = string( name );
        return commitFile( std::move( changed ) );
    }

    bool EditorNetPlaySessionSubsystem::PresetStore::selectPreset( string_view name )
    {
        if ( findPresetIndex( name ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "NetPlayPresets.NoMultiplayerPresetNamed", "No multiplayer preset named '%#'", string( name ) );
            return false;
        }
        EditorNetPlayPresetFile changed = _file;
        changed._selectedPresetName     = string( name );
        return commitFile( std::move( changed ) );
    }

    bool EditorNetPlaySessionSubsystem::PresetStore::removePreset( string_view name )
    {
        const optional<uint32> presetIndex = findPresetIndex( name );
        if ( presetIndex.has_value() == false )
        {
            SW_LOG_ERROR_ID( "NetPlayPresets.NoMultiplayerPresetNamed", "No multiplayer preset named '%#'", string( name ) );
            return false;
        }
        EditorNetPlayPresetFile changed = _file;
        VectorUtil::removeAt( changed._listPreset, *presetIndex );
        if ( changed._selectedPresetName == name )
            changed._selectedPresetName.clear();
        return commitFile( std::move( changed ) );
    }

    const EditorNetPlayParams* EditorNetPlaySessionSubsystem::PresetStore::findPreset( string_view name ) const
    {
        const optional<uint32> presetIndex = findPresetIndex( name );
        return presetIndex.has_value() == false ? nullptr : &_file._listPreset[*presetIndex]._settings;
    }

    AbsolutePath EditorNetPlaySessionSubsystem::PresetStore::getDefaultFilePath()
    {
        return EditorPaths::resolveEditorStateFile( kFileName );
    }

    expected<void> EditorNetPlaySessionSubsystem::PresetStore::validateConsistent( const EditorNetPlayPresetFile& file )
    {
        for ( size_t presetIndex = 0; presetIndex < file._listPreset.size(); ++presetIndex )
        {
            if ( file._listPreset[presetIndex]._name.empty() )
                return unexpected( Error{ Error::Type::InvalidArgument, "a preset has no name", to_string( presetIndex ) } );
        }
        const EditorNetPlayPreset* pDuplicate = VectorUtil::findDuplicateBy<&EditorNetPlayPreset::_name>( file._listPreset );
        if ( pDuplicate != nullptr )
            return unexpected( Error{ Error::Type::AlreadyExists, "a preset name appears twice", pDuplicate->_name } );
        const bool bSelectedFound = file._selectedPresetName.empty() || VectorUtil::containsBy<&EditorNetPlayPreset::_name>( file._listPreset, file._selectedPresetName );
        if ( bSelectedFound == false )
            return unexpected( Error{ Error::Type::NotFound, "the selected preset is not in the list", file._selectedPresetName } );
        return {};
    }

    optional<uint32> EditorNetPlaySessionSubsystem::PresetStore::findPresetIndex( string_view name ) const
    {
        return VectorUtil::findIndexBy<&EditorNetPlayPreset::_name, uint32>( _file._listPreset, name );
    }

    bool EditorNetPlaySessionSubsystem::PresetStore::commitFile( EditorNetPlayPresetFile&& file )
    {
        if ( _filePath.empty() )
        {
            SW_LOG_ERROR_ID( "NetPlayPresets.MultiplayerPresetsChangedBefore", "Multiplayer presets were changed before a preset file was loaded - nothing written" );
            return false;
        }
        if ( JSONSerializer::saveToFile( _filePath, &file, *EditorNetPlayPresetFile::StaticType() ) == false )
        {
            SW_LOG_ERROR_ID( "NetPlayPresets.MultiplayerPresetsCouldNot", "Multiplayer presets could not be saved to %#", _filePath.str() );
            return false;
        }
        _file = std::move( file );
        return true;
    }
} // namespace sw::editor
