#include "pch.h"

#include "Editor/Common/Commands/Diagnostics/EditorGlobalVariableCommands.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Path/PathRules.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    namespace
    {
        struct EditorGlobalVariableCommandsInternal
        {
            static constexpr const utf8* kSessionPresetName = "editor_session";
            static constexpr const utf8* kRootName          = "GlobalVariablesPreset";

            static void appendVariable( XMLNode& root, const GlobalVariableInfo& info )
            {
                XMLNode varNode = root.appendChild( "Var" );
                varNode.appendAttribute( "name", info._name );
                varNode.appendAttribute( "type", info.getTypeName() );
                varNode.appendAttribute( "value", info.getValueAsString() );
            }

            /** @brief 문서의 변수 줄마다 `func( info, value )` 를 부릅니다. 등록되지 않은 이름은 건너뜁니다. */
            template <typename TFunc>
            static void forEachVariable( const XMLDocument& doc, TFunc&& func )
            {
                const XMLNode root = doc.getRoot();
                if ( root.isValid() == false )
                    return;
                GlobalVariableManager& gvm = editor::getSubsystem<GlobalVariableManager>();
                for ( XMLNode varNode = root.findChild( "Var" ); varNode.isValid(); varNode = varNode.findNextSibling( "Var" ) )
                {
                    const utf8* pName  = varNode.findAttribute( "name" );
                    const utf8* pValue = varNode.findAttribute( "value" );
                    if ( pName == nullptr || pValue == nullptr )
                        continue;
                    GlobalVariableInfo* pInfo = gvm.findVariable( pName );
                    if ( pInfo != nullptr )
                        func( *pInfo, pValue );
                }
            }
        };
    } // namespace

    AbsolutePath EditorGlobalVariableCommands::getPresetFolderPath()
    {
        // 앱이 쓰는 상태라 팩 밖이다 — 팩 안(`data/presets/globalvars`)에 두면 쿠킹이 게임 팩에 싣는다. 팩마다 폴더를 나눈다.
        const AbsolutePath stateDir = EditorPaths::getEditorStateFolder();
        if ( stateDir.empty() )
            return {};
        const string packName{ PathText::getFileNamePart( PathRules::trimTrailingSlashes( editor::getSubsystem<const GameConfig>()._packRoot.get() ) ) };
        return stateDir.join( "GlobalVariablePresets" ).join( packName );
    }

    DiskPath EditorGlobalVariableCommands::getComponentPresetFolderPath()
    {
        return EditorPaths::findContentFolder( PathText::joinPath( PathText::joinPath( editor::getSubsystem<const GameConfig>()._packRoot.get(), constant::path::kDataFolder ), constant::path::kPresetsFolder ) );
    }

    vector<DiskPath> EditorGlobalVariableCommands::collectComponentPresetFolderPaths()
    {
        return EditorPaths::collectGamePackFolders( PathText::joinPath( constant::path::kDataFolder, constant::path::kPresetsFolder ) );
    }

    string EditorGlobalVariableCommands::makePresetText( string_view presetName )
    {
        GlobalVariableManager& gvm = editor::getSubsystem<GlobalVariableManager>();

        XMLDocument doc;
        XMLNode     root = doc.appendRoot( EditorGlobalVariableCommandsInternal::kRootName );
        root.appendAttribute( "name", string{ presetName } );

        vector<GlobalVariableInfo*> listVariable;
        gvm.collectVariables( listVariable );
        for ( const GlobalVariableInfo* pInfo : listVariable )
        {
            // 테스트용은 저장하지 않는다. 프리셋에 `gv_profileFrames` 가 들어가면 불러온 에디터가 N 프레임 뒤 스스로 꺼지고,
            // `gv_crashTest` 가 들어가면 일부러 죽는다. 실행 한 번에만 줄 스위치다.
            const bool bSkipVariable = pInfo->_pData == nullptr || pInfo->_bTestOnly;
            if ( bSkipVariable )
                continue;

            EditorGlobalVariableCommandsInternal::appendVariable( root, *pInfo );
        }

        return doc.saveToString();
    }

    AssetWriteResult EditorGlobalVariableCommands::savePreset( AssetWriter& writer, const DiskPath& filePath, const string& presetName )
    {
        const string text = makePresetText( presetName );
        return writer.save( filePath, [&text]( const AbsolutePath& writable )
        { return AssetComposer::saveText( writable, AssetSaveText::makeComplete( text ) ); } );
    }

    bool EditorGlobalVariableCommands::loadPreset( const DiskPath& filePath )
    {
        string presetText;
        return FileUtil::readTextFile( filePath, presetText ).has_value() && applyPresetText( presetText );
    }

    bool EditorGlobalVariableCommands::applyPresetText( string_view presetText )
    {
        XMLDocument doc;
        if ( doc.parse( presetText ) == false || doc.getRoot().isValid() == false )
            return false;
        EditorGlobalVariableCommandsInternal::forEachVariable( doc, []( GlobalVariableInfo& info, const utf8* pValue )
        {
            // 프리셋 파일에 테스트용 변수가 들어 있어도 그 값은 적용하지 않는다.
            if ( info._bTestOnly )
                return;
            // 옛 프리셋의 enum 숫자가 지금 열거자가 아니거나 칸에 담기지 않으면 거절된다. 조용히 넘기지 않고 알린다.
            if ( info.setValueFromString( pValue ) == false )
                SW_LOG_WARNING_ID( "EditorGlobalVariables.PresetValueRejected", "프리셋 값을 적용하지 않았다: %# = '%#' (%# 형식이 받지 않는 값)", info._name, pValue, info.getTypeName() );
        } );
        return true;
    }

    vector<string> EditorGlobalVariableCommands::collectPresetVariables( const DiskPath& filePath )
    {
        vector<string> listName;
        XMLDocument    doc;
        if ( doc.loadFromFile( filePath ) )
        {
            EditorGlobalVariableCommandsInternal::forEachVariable( doc, [&listName]( const GlobalVariableInfo& info, const utf8* /*pValue*/ )
            {
                if ( info._bTestOnly == false )
                    listName.push_back( info._name );
            } );
        }
        return listName;
    }

    string EditorGlobalVariableCommands::captureValues( const vector<string>& listName )
    {
        GlobalVariableManager& gvm = editor::getSubsystem<GlobalVariableManager>();
        XMLDocument            doc;
        XMLNode                root = doc.appendRoot( EditorGlobalVariableCommandsInternal::kRootName );
        for ( const string& name : listName )
        {
            const GlobalVariableInfo* pInfo = gvm.findVariable( name );
            if ( pInfo != nullptr )
                EditorGlobalVariableCommandsInternal::appendVariable( root, *pInfo );
        }
        return doc.saveToString();
    }

    bool EditorGlobalVariableCommands::restoreValues( string_view text )
    {
        XMLDocument doc;
        if ( doc.parse( text, "global variable undo" ) == false )
            return false;
        EditorGlobalVariableCommandsInternal::forEachVariable( doc, []( GlobalVariableInfo& info, const utf8* pValue )
        {
            if ( info.setValueFromString( pValue ) == false )
                SW_LOG_WARNING_ID( "EditorGlobalVariables.UndoValueRejected", "되돌리기 값을 적용하지 않았다: %# = '%#'", info._name, pValue );
        } );
        return true;
    }

    AbsolutePath EditorGlobalVariableCommands::getSessionPresetPath()
    {
        return getPresetFolderPath().join( "editor_session.gvpreset.xml" );
    }

    string EditorGlobalVariableCommands::makeSessionPresetText()
    {
        return makePresetText( EditorGlobalVariableCommandsInternal::kSessionPresetName );
    }

    AssetWriteResult EditorGlobalVariableCommands::saveSessionPreset( AssetWriter& writer )
    {
        return savePreset( writer, getSessionPresetPath(), EditorGlobalVariableCommandsInternal::kSessionPresetName );
    }
} // namespace sw::editor
