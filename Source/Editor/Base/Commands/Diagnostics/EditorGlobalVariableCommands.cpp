#include "pch.h"

#include "Editor/Base/Commands/Diagnostics/EditorGlobalVariableCommands.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Path/PathRules.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Config/GameConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 전역 변수 프리셋의 루트(`<GlobalVariablesPreset name>`)입니다. 되돌리기 단계의 글은 이름을 적지 않는다. */
    REFLECT()
    struct GlobalVariablePresetDef
    {
        REFLECT_BODY();

        PROPERTY()
        string _name;
    };

    /** @brief 프리셋의 변수 한 줄(`<Var name type value>`)입니다. */
    REFLECT()
    struct GlobalVariablePresetEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name;
        PROPERTY()
        string _type; ///< 사람이 읽으라고 적는다. 값은 등록된 변수의 형식으로 푼다
        PROPERTY( Required )
        string _value;
    };

    namespace
    {
        struct EditorGlobalVariableCommandsInternal
        {
            static constexpr const utf8* kSessionPresetName = "editor_session";
            static constexpr const utf8* kRootName          = "GlobalVariablesPreset";
            static constexpr const utf8* kVariableTag       = "Var";

            static void appendVariable( XMLNode& root, const GlobalVariableInfo& info )
            {
                GlobalVariablePresetEntryDef def;
                def._name  = info._name;
                def._type  = info.getTypeName();
                def._value = info.getValueAsString();
                XMLFields::writeProperties( root.appendChild( kVariableTag ), def );
            }

            /** @brief 문서의 변수 줄마다 `func( info, value )` 를 부릅니다. 등록되지 않은 이름과 칸이 틀린 줄(오류를 남긴다)은 건너뜁니다. */
            template <typename TFunc>
            static void forEachVariable( const XMLDocument& doc, TFunc&& func )
            {
                const XMLNode root = doc.getRoot();
                if ( root.isValid() == false )
                    return;
                GlobalVariableManager& gvm = editor::EditorSubsystem::getSubsystem<GlobalVariableManager>();
                for ( const XMLNode varNode : root.children( kVariableTag ) )
                {
                    const auto [def, bRead]   = XMLFields::readPropertiesAndReport<GlobalVariablePresetEntryDef>( varNode, kRootName );
                    GlobalVariableInfo* pInfo = bRead ? gvm.findVariable( def._name ) : nullptr;
                    if ( pInfo != nullptr )
                        func( *pInfo, def._value.c_str() );
                }
            }

            /** @brief 현재 전역 변수 값을 이름 @p presetName 의 프리셋 XML 글로 만듭니다(저장과 자동 저장 사본이 같은 글이다). */
            static string makePresetText( string_view presetName )
            {
                GlobalVariableManager& gvm = editor::EditorSubsystem::getSubsystem<GlobalVariableManager>();

                XMLDocument             doc;
                XMLNode                 root = doc.appendRoot( EditorGlobalVariableCommandsInternal::kRootName );
                GlobalVariablePresetDef head;
                head._name = presetName;
                XMLFields::writeProperties( root, head );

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
        };
    } // namespace

    AbsolutePath EditorGlobalVariableCommands::getPresetFolderPath()
    {
        // 앱이 쓰는 상태라 팩 밖이다 — 팩 안(`definitions/presets/globalvars`)에 두면 쿠킹이 게임 팩에 싣는다. 팩마다 폴더를 나눈다.
        const AbsolutePath stateDir = EditorPaths::getEditorStateFolder();
        if ( stateDir.empty() )
            return {};
        const string packName = editor::EditorSubsystem::getSubsystem<const GameConfig>()._gameName;
        return stateDir.join( "GlobalVariablePresets" ).join( packName );
    }

    DiskPath EditorGlobalVariableCommands::getComponentPresetFolderPath()
    {
        return EditorPaths::findContentFolder( PathUtil::joinPath( PathUtil::joinPath( editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot.get(), constant::path::kDefinitionsFolder ), constant::path::kPresetsFolder ) );
    }

    vector<DiskPath> EditorGlobalVariableCommands::collectComponentPresetFolderPaths()
    {
        return EditorPaths::collectGamePackFolders( PathUtil::joinPath( constant::path::kDefinitionsFolder, constant::path::kPresetsFolder ) );
    }

    AssetWriteResult EditorGlobalVariableCommands::savePreset( AssetWriter& writer, const DiskPath& filePath, const string& presetName )
    {
        const string text = EditorGlobalVariableCommandsInternal::makePresetText( presetName );
        return writer.save( filePath, [&text]( const AbsolutePath& writable )
        { return AssetComposer::saveText( writable, AssetComposer::SaveText::makeComplete( text ) ); } );
    }

    bool EditorGlobalVariableCommands::loadPreset( const DiskPath& filePath )
    {
        string presetText;
        return FileUtil::readTextFile( filePath, presetText ).has_value() && applyPresetText( presetText );
    }

    bool EditorGlobalVariableCommands::applyPresetText( string_view presetText )
    {
        XMLDocument doc;
        if ( doc.parse( presetText ) == false )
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
        GlobalVariableManager& gvm = editor::EditorSubsystem::getSubsystem<GlobalVariableManager>();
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

    AbsolutePath EditorGlobalVariableCommands::getSessionPresetPath()
    {
        return getPresetFolderPath().join( "editor_session.gvpreset.xml" );
    }

    string EditorGlobalVariableCommands::makeSessionPresetText()
    {
        return EditorGlobalVariableCommandsInternal::makePresetText( EditorGlobalVariableCommandsInternal::kSessionPresetName );
    }

    AssetWriteResult EditorGlobalVariableCommands::saveSessionPreset( AssetWriter& writer )
    {
        return savePreset( writer, getSessionPresetPath(), EditorGlobalVariableCommandsInternal::kSessionPresetName );
    }
} // namespace sw::editor

#include "EditorGlobalVariableCommands.cpp.gen.inl"
