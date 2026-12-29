#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorToolAssetCommands.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Scene/EditorInspectorCommands.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Shell/Widget/Model/EditorDisplayNameUtil.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Visual/2D/Sprite/SpriteClipAsset.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/TileMap/TileMapData.h"
#include "Engine/World/TileMap/TileSetAsset.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @struct ToolDocumentDef
         * @brief 도구 문서 종류 하나입니다. 로그와 상태 문구에 쓰는 이름, 경로가 비었을 때 여는 에디터 기본 파일을 가지고 있습니다.
         * @details 읽기, 쓰기, 실패 알림은 `loadToolDocument` 와 `saveToolDocument` 하나씩만 있다. 종류마다 다른 것은 이 기술자와
         *          파일 IO 오버로드(`readDocument` / `writeDocument`)뿐이다.
         */
        struct ToolDocumentDef
        {
            const utf8* _pLabel;           ///< "animation graph" 처럼 로그와 상태 문구에 들어가는 이름
            const utf8* _pDefaultFileName; ///< 경로가 비었을 때 여는 기본 파일(`State/Editor` 아래 이름). nullptr 이면 기본 문서가 없다
        };

        constexpr ToolDocumentDef kAnimationGraphDocument{ "animation graph", EditorPaths::kAnimationGraphDocumentFileName };
        constexpr ToolDocumentDef kDialogueGraphDocument{ "dialogue graph", EditorPaths::kDialogueGraphDocumentFileName };
        constexpr ToolDocumentDef kSpriteClipDocument{ "sprite clip", EditorPaths::kSpriteClipDocumentFileName };
        constexpr ToolDocumentDef kTileMapDocument{ "tile map", nullptr };
        constexpr ToolDocumentDef kTileSetDocument{ "tile set", nullptr };
        constexpr ToolDocumentDef kSequenceDocument{ "sequence", nullptr };

        struct EditorToolAssetCommandsInternal
        {
            static constexpr const utf8* kProbeFileSuffix = ".savecheck"; ///< 저장 전 읽어 보는 사본의 꼬리(종류 표에 없어 핫 리로드가 보지 않는다)

            /** @brief 도구 문서 경로가 어느 자리를 쓰는지입니다 - 읽기는 있는 파일, 쓰기는 쓸 자리(없는 전역 id 도)다. 둘은 있는 파일에서 같은 자리다(R7). */
            ENUM()
            enum class DocumentUse : uint8
            {
                Read,
                Write,
            };

            /** @brief 도구 문서 경로(절대 경로 또는 에셋 id)를 디스크 경로로 풉니다. 비었거나 못 풀면 빈 경로입니다. */
            static DiskPath resolveToolDocumentPath( string_view path, const DocumentUse use )
            {
                if ( path.empty() )
                    return {};
                const optional<DiskPath> diskPath = use == DocumentUse::Read ? EditorPaths::resolveReadPath( path ) : EditorPaths::resolveWritePath( path );
                return diskPath.value_or( DiskPath{} );
            }

            /**
             * @brief 문서 경로입니다. 열린 문서 경로가 비면 기본 문서 경로이고, 둘 다 없으면 빈 문자열입니다.
             * @details 빈 경로를 파일 계층까지 넘기면 `File not found: ` 처럼 이름이 빈 오류가 남는다. 그래서 부르는 쪽(`loadToolDocument`,
             *          `saveToolDocument`)이 빈 경로를 먼저 거른다.
             */
            static DiskPath resolveDocumentPath( const ToolDocumentDef& desc, string_view path, const DocumentUse use )
            {
                if ( path.empty() == false )
                    return resolveToolDocumentPath( path, use );
                if ( desc._pDefaultFileName == nullptr )
                    return {};
                return EditorPaths::resolveEditorStateFile( desc._pDefaultFileName );
            }

            // 도구 문서는 디스크 파일이다(받은 에셋 id 를 낱개 파일로 풀었거나 `State/Editor` 기본 문서) — 디스크 입구로 읽는다. 저장(`writeDocument`)도 디스크다.
            template <typename TAsset>
            [[nodiscard]] static bool readDocument( TAsset& outData, const DiskPath& resolved )
            {
                return outData.loadFromFile( resolved );
            }

            template <typename TAsset>
            [[nodiscard]] static bool writeDocument( const TAsset& data, const AbsolutePath& resolved )
            {
                return data.saveToFile( resolved );
            }

            /** @brief 타일셋은 런타임 읽기 그대로 읽는다(규칙 위반은 그 읽기가 로그로 남긴다). */
            [[nodiscard]] static bool readDocument( TileSetContent& outData, const DiskPath& resolved )
            {
                string       text;
                TileSetAsset asset;
                if ( FileUtil::readTextFile( resolved, text ).has_value() == false || asset.loadFromDetachedText( text, resolved.str() ) == false )
                    return false;
                outData = asset.getContent();
                return true;
            }

            [[nodiscard]] static bool writeDocument( const TileSetContent& data, const AbsolutePath& resolved )
            {
                return FileUtil::writeFile( resolved, data.saveToString() ).has_value();
            }

            [[nodiscard]] static bool writeDocument( const TileMapData& data, const AbsolutePath& resolved )
            {
                return data.save( resolved );
            }

            /** @brief 상태 문구에 보일 경로입니다. 받은 경로(에셋 id)가 있으면 그것이고, 없으면 해석한 경로입니다. */
            static string makeShownPath( string_view path, const string& resolved ) { return path.empty() ? resolved : string{ path }; }

            /**
             * @brief 도구 문서를 읽고 어떻게 됐는지 돌려줍니다. 파일이 없음(새 문서), 읽음, 있는데 읽지 못함(깨졌거나 새 형식) 중 하나입니다.
             * @details 다섯 종류가 같은 형태로 알린다. 읽지 못하면 경고 한 줄(`Could not read the <종류> '<경로>'`)을 남기고, @p pOutStatus 가
             *          있으면 패널 상태 문구(`EdStatus` 의 `ToolDocumentNoFile` · `ToolDocumentNoFileAt` · `ToolDocumentReadFailed` · `LoadedPath`)를 쓴다.
             */
            template <typename TAsset>
            static ToolAssetLoadResult loadToolDocument( const ToolDocumentDef& desc, TAsset& outData, string_view path, string* pOutStatus )
            {
                const DiskPath resolved = resolveDocumentPath( desc, path, DocumentUse::Read );
                if ( resolved.empty() || FileUtil::isRegularFile( resolved ) == false )
                {
                    if ( pOutStatus != nullptr )
                    {
                        *pOutStatus = resolved.empty() ? SW_LOCKEYFORMAT( "EdStatus", "ToolDocumentNoFile", TextArgumentList().addText( "type", desc._pLabel ) )
                                                       : SW_LOCKEYFORMAT( "EdStatus", "ToolDocumentNoFileAt", TextArgumentList().addText( "path", makeShownPath( path, resolved.str() ) ) );
                    }
                    return ToolAssetLoadResult::Missing;
                }
                if ( readDocument( outData, resolved ) == false )
                {
                    SW_LOG_WARNING_ID( "EditorToolAssetCommands.CouldNotReadMalformed", "Could not read the %# '%#' (malformed or a newer format)", desc._pLabel, resolved.str() );
                    if ( pOutStatus != nullptr )
                        *pOutStatus = SW_LOCKEYFORMAT( "EdStatus", "ToolDocumentReadFailed", TextArgumentList().addText( "path", makeShownPath( path, resolved.str() ) ) );
                    return ToolAssetLoadResult::Malformed;
                }
                if ( pOutStatus != nullptr )
                    *pOutStatus = SW_LOCKEYFORMAT( "EdStatus", "LoadedPath", TextArgumentList().addText( "path", makeShownPath( path, resolved.str() ) ) );
                return ToolAssetLoadResult::Loaded;
            }

            /** @brief 도구 문서를 씁니다. 경로 없음과 쓰기 실패를 모두 오류 한 줄로 알리므로, 호출부가 반환값을 버려도 조용히 넘어가지 않습니다. */
            template <typename TAsset>
            [[nodiscard]] static bool saveToolDocument( AssetWriter& writer, const ToolDocumentDef& desc, const TAsset& data, string_view path )
            {
                const DiskPath resolved = resolveDocumentPath( desc, path, DocumentUse::Write );
                if ( resolved.empty() )
                {
                    SW_LOG_ERROR_ID( "EditorToolAssetCommands.FailedSaveNoFile", "Failed to save the %# - no file path and no default file", desc._pLabel );
                    return false;
                }
                // 다시 읽지 못할 문서가 멀쩡한 파일을 덮지 않게, 옆에 써서 읽어 본 뒤에 덮는다(쓰기는 값을 검사하지 않고 읽기가 검사한다).
                bool                   bReadsBack = true;
                const AssetWriteResult saved      = writer.save( resolved, [&data, &bReadsBack]( const AbsolutePath& writable )
                {
                    const AbsolutePath probePath = writable.appendSuffix( kProbeFileSuffix );
                    TAsset             readBack;
                    const bool         bProbeWritten = writeDocument( data, probePath );
                    bReadsBack                       = bProbeWritten == false || readDocument( readBack, probePath );
                    if ( bProbeWritten )
                        (void)FileUtil::removeFile( probePath );
                    return bProbeWritten && bReadsBack && writeDocument( data, writable );
                } );
                if ( bReadsBack == false )
                {
                    SW_LOG_ERROR_ID( "EditorToolAssetCommands.WouldNotReadBack", "The %# was not saved to '%#' - the file could not be read back (see the log above), so the saved file is kept", desc._pLabel, resolved.str() );
                    return false;
                }
                if ( saved == AssetWriteResult::Refused )
                    return false; // 문이 이미 알렸다
                if ( saved == AssetWriteResult::Failed )
                {
                    SW_LOG_ERROR_ID( "EditorToolAssetCommands.FailedSave", "Failed to save the %# to '%#'", desc._pLabel, resolved.str() );
                    return false;
                }
                SW_LOG_INFO_ID( "EditorToolAssetCommands.Saved", "Saved the %# to '%#'", desc._pLabel, resolved.str() );
                return true;
            }

            /** @brief 스프라이트 클립 문서가 아닌 이미지인지입니다. 그런 경로는 문서로 읽지 않고 아틀라스로 씁니다. */
            static bool isAtlasImagePath( string_view path )
            {
                return EditorAssetTypeRegistry::matches( EditorAssetType{ SpriteClipAsset::kAssetType }, path ) &&
                       EditorAssetTypeRegistry::matches( EditorAssetType{ Texture2D::kAssetType }, path );
            }

            // 문서 형식마다 종류 기술자 하나. 표에 없는 형식은 공개 템플릿이 컴파일되지 않는다.
            static const ToolDocumentDef& getDocumentDef( const AnimationGraphAsset& /*data*/ ) { return kAnimationGraphDocument; }
            static const ToolDocumentDef& getDocumentDef( const DialogueGraphAsset& /*data*/ ) { return kDialogueGraphDocument; }
            static const ToolDocumentDef& getDocumentDef( const TileMapData& /*data*/ ) { return kTileMapDocument; }
            static const ToolDocumentDef& getDocumentDef( const TileSetContent& /*data*/ ) { return kTileSetDocument; }
            static const ToolDocumentDef& getDocumentDef( const SpriteClipAsset& /*data*/ ) { return kSpriteClipDocument; }
            static const ToolDocumentDef& getDocumentDef( const SequenceAsset& /*data*/ ) { return kSequenceDocument; }

            /**
             * @brief 인스턴스와 프리팹 기본값(CDO)의 컴포넌트 프로퍼티 차이를 모읍니다.
             * @details 컴포넌트는 안정 키(`타입#n`)로 짝짓고, 값은 `PropertySerializer` 한 벌로 비교하고 기록한다. 타입 이름으로 짝지으면 같은 타입의
             *          두 번째 컴포넌트가 첫 번째의 원형과 비교되고, 비트필드를 바이트째 비교하면 같은 바이트의 다른 플래그까지 오버라이드로 보이므로 주의한다.
             */
            static void collectComponentOverrides( GameObject* pInstance, const GameObject* pCdo, vector<PrefabOverrideItem>& outOverrides )
            {
                if ( pInstance == nullptr || pCdo == nullptr )
                    return;
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                for ( Component* pInstanceComponent : pInstance->getComponents() )
                {
                    if ( pInstanceComponent == nullptr || pInstanceComponent->getTypeInfo() == nullptr )
                        continue;
                    const TypeInfo*  pTypeInfo = pInstanceComponent->getTypeInfo();
                    const string     key       = ComponentStableKey::makeKey( pInstanceComponent );
                    const Component* pCdoComp  = ComponentStableKey::findComponent( pCdo, key );
                    if ( pCdoComp == nullptr || pCdoComp->getTypeInfo() != pTypeInfo )
                        continue;

                    pTypeInfo->forEachProperty(
                        [&]( const PropertyInfo& prop )
                    {
                        if ( prop._metadata->hasFlag( PropertyMetadataFlag::Transient ) )
                            return;
                        PrefabOverrideItem item{};
                        item._componentName   = pTypeInfo->getDisplayName();
                        item._componentKey    = key;
                        item._propertyName    = prop._name.c_str();
                        item._propertyLabel   = EditorDisplayNameUtil::chooseLabel( prop._metadata->getEditor()._displayName, prop._name.c_str() );
                        item._defaultValue    = PropertySerializer::formatPropertyText( prop, ObjectAddress{ pCdoComp }, context );
                        item._overriddenValue = PropertySerializer::formatPropertyText( prop, ObjectAddress{ pInstanceComponent }, context );
                        item._bModified       = ( PropertySerializer::isPropertyValueEqual( prop, ObjectAddress{ pCdoComp }, ObjectAddress{ pInstanceComponent }, context ) == false );
                        outOverrides.push_back( std::move( item ) );
                    } );
                }
            }

            /**
             * @brief 오버라이드 하나를 원형(CDO)의 값으로 되돌리고 되돌리기 기록을 남깁니다. 값을 옮기지 못하면 false 이고 항목은 그대로입니다.
             * @details 그 프로퍼티만 옮기고(비트필드는 그 비트만, 컨테이너는 원소째) 컴포넌트에 알린다(`onPropertyChanged`). 알리지 않으면
             *          되돌린 값이 화면에 반영되지 않는다.
             */
            static bool revertComponentOverride( GameObject* pInstance, const GameObject* pCdo, PrefabOverrideItem& item )
            {
                EditorTransaction transaction;
                if ( pInstance == nullptr || pCdo == nullptr )
                    return false;
                Component*       pInstanceComponent   = ComponentStableKey::findComponent( pInstance, item._componentKey );
                const Component* pCdoComp             = ComponentStableKey::findComponent( pCdo, item._componentKey );
                const bool       bNoMatchingComponent = pInstanceComponent == nullptr || pCdoComp == nullptr || pInstanceComponent->getTypeInfo() == nullptr ||
                                                        pInstanceComponent->getTypeInfo() != pCdoComp->getTypeInfo();
                if ( bNoMatchingComponent )
                {
                    SW_LOG_WARNING_ID( "EditorToolAssetCommands.PrefabOverrideNoMatching", "Prefab override '%#.%#' has no matching component to revert", item._componentKey.c_str(), item._propertyName.c_str() );
                    return false;
                }
                const PropertyInfo* pProp = pInstanceComponent->getTypeInfo()->findProperty( hashed_string( item._propertyName.c_str() ) );
                if ( pProp == nullptr )
                    return false;

                // 값을 옮기지 못했으면 되돌렸다고 표시하지 않고 되돌리기 기록도 남기지 않는다.
                const bool bReverted = transaction.modify( pInstance, "Revert Prefab Override", [pProp, pCdoComp, pInstanceComponent]
                {
                    if ( PropertySerializer::copyPropertyValue( *pProp, ObjectAddress{ pCdoComp }, MutableObjectAddress{ pInstanceComponent }, SerializeContext::getDefault( SerializePurpose::Authoring ) ) == false )
                        return false;
                    pInstanceComponent->onPropertyChanged( pProp->getPropertyName() );
                    return true;
                } );
                if ( bReverted == false )
                {
                    SW_LOG_WARNING_ID( "EditorToolAssetCommands.PrefabOverrideCouldNot", "Prefab override '%#.%#' could not be reverted", item._componentKey.c_str(), item._propertyName.c_str() );
                    return false;
                }
                item._overriddenValue = item._defaultValue;
                item._bModified       = false;
                return true;
            }

            /** @brief @p pObject 가 인스턴스인 프리팹의 경로입니다(`EditorWorkspaceSubsystem::findPrefabPath`). 프리팹 인스턴스가 아니거나 작업 공간이 없으면 빈 글입니다. */
            static string findInstancePrefabPath( const sw::GameObject* pObject )
            {
                const EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
                return pObject != nullptr && pWorkspace != nullptr ? string{ pWorkspace->findPrefabPath( pObject ) } : string{};
            }
        };
    } // namespace

    template <typename TDocument>
    ToolAssetLoadResult EditorToolAssetCommands::loadToolDocument( TDocument& outData, string_view path, string* pOutStatus )
    {
        if constexpr ( std::is_same_v<TDocument, SpriteClipAsset> )
        {
            outData.clear();
            // 클립 문서가 아닌 이미지는 문서로 읽지 않는다. 그 이미지를 아틀라스로 삼아 새 클립을 시작한다.
            if ( EditorToolAssetCommandsInternal::isAtlasImagePath( path ) )
            {
                outData._atlasPath = string{ path };
                if ( pOutStatus != nullptr )
                    *pOutStatus = SW_LOCKEY( "EdStatus", "SpriteClipAtlasFromTexture" );
                return ToolAssetLoadResult::Loaded;
            }
        }
        return EditorToolAssetCommandsInternal::loadToolDocument( EditorToolAssetCommandsInternal::getDocumentDef( outData ), outData, path, pOutStatus );
    }

    template <typename TDocument>
    bool EditorToolAssetCommands::saveToolDocument( AssetWriter& writer, const TDocument& data, string_view path )
    {
        return EditorToolAssetCommandsInternal::saveToolDocument( writer, EditorToolAssetCommandsInternal::getDocumentDef( data ), data, path );
    }

    // 헤더에는 선언만 있어 문서 형식 여섯을 여기서 실체화한다(`getDocumentDef` 표와 같은 목록).
    template ToolAssetLoadResult EditorToolAssetCommands::loadToolDocument( AnimationGraphAsset&, string_view, string* );
    template ToolAssetLoadResult EditorToolAssetCommands::loadToolDocument( DialogueGraphAsset&, string_view, string* );
    template ToolAssetLoadResult EditorToolAssetCommands::loadToolDocument( TileMapData&, string_view, string* );
    template ToolAssetLoadResult EditorToolAssetCommands::loadToolDocument( TileSetContent&, string_view, string* );
    template ToolAssetLoadResult EditorToolAssetCommands::loadToolDocument( SpriteClipAsset&, string_view, string* );
    template ToolAssetLoadResult EditorToolAssetCommands::loadToolDocument( SequenceAsset&, string_view, string* );
    template bool                EditorToolAssetCommands::saveToolDocument( AssetWriter&, const AnimationGraphAsset&, string_view );
    template bool                EditorToolAssetCommands::saveToolDocument( AssetWriter&, const DialogueGraphAsset&, string_view );
    template bool                EditorToolAssetCommands::saveToolDocument( AssetWriter&, const TileMapData&, string_view );
    template bool                EditorToolAssetCommands::saveToolDocument( AssetWriter&, const TileSetContent&, string_view );
    template bool                EditorToolAssetCommands::saveToolDocument( AssetWriter&, const SpriteClipAsset&, string_view );
    template bool                EditorToolAssetCommands::saveToolDocument( AssetWriter&, const SequenceAsset&, string_view );

    bool EditorToolAssetCommands::hasToolDocument( string_view path )
    {
        const DiskPath resolved = EditorToolAssetCommandsInternal::resolveToolDocumentPath( path, EditorToolAssetCommandsInternal::DocumentUse::Read );
        return resolved.empty() == false && FileUtil::isRegularFile( resolved );
    }

    string EditorToolAssetCommands::describeSaveResult( bool bSaved, string_view path )
    {
        if ( bSaved )
            return SW_LOCKEYFORMAT( "EdStatus", "SavedPath", TextArgumentList().addText( "path", path ) );
        return SW_LOCKEYFORMAT( "EdStatus", "SaveFailedPath", TextArgumentList().addText( "path", path ) );
    }

    string EditorToolAssetCommands::describeWriteResult( AssetWriteResult result )
    {
        switch ( result )
        {
            case AssetWriteResult::Written:
                return SW_LOCKEY( "EdStatus", "Saved" );
            case AssetWriteResult::Refused:
                return SW_LOCKEY( "EdStatus", "NotSavedReadOnly" );
            case AssetWriteResult::Failed:
                break;
        }
        return SW_LOCKEY( "EdStatus", "NotSavedWriteFailed" );
    }

    void EditorToolAssetCommands::collectPrefabOverrides( GameObject* pObject, string_view focusedPrefabPath, string& outPrefabPath,
                                                          string& outInstanceName, vector<PrefabOverrideItem>& outOverrides,
                                                          vector<string>& outNestedPrefabs )
    {
        outOverrides.clear();
        outNestedPrefabs.clear();
        const string      instancePath = EditorToolAssetCommandsInternal::findInstancePrefabPath( pObject );
        GameObject* const pInstance    = instancePath.empty() ? nullptr : pObject; // 프리팹 인스턴스가 아닌 오브젝트는 비교할 원형이 없다
        outInstanceName                = pInstance != nullptr ? string{ pInstance->getName().c_str() } : string{};
        outPrefabPath                  = pInstance != nullptr ? instancePath : string{ focusedPrefabPath };

        if ( outPrefabPath.empty() )
            return;

        const shared_ptr<const PrefabAsset> pLoaded = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().loadPrefab( outPrefabPath );
        if ( pLoaded == nullptr || pLoaded->isValid() == false )
            return;

        pLoaded->collectReferencedPrefabPaths( outNestedPrefabs );

        if ( pInstance == nullptr )
            return;

        // 비교용 원형은 속성 격자의 기본값과 같은 하나다(`EditorDefaultObjectSubsystem` 가 씬 밖에 펼쳐 두고, 프리팹을 다시 읽으면 새로 펼친다).
        EditorToolAssetCommandsInternal::collectComponentOverrides( pInstance, editor::EditorSubsystem::getSubsystem<EditorDefaultObjectSubsystem>().loadPrefabDefaultObject( outPrefabPath ), outOverrides );
    }

    bool EditorToolAssetCommands::revertPrefabOverride( GameObject* pInstance, PrefabOverrideItem& item )
    {
        const string prefabPath = EditorToolAssetCommandsInternal::findInstancePrefabPath( pInstance );
        if ( prefabPath.empty() )
            return false; // 고른 것이 바뀌어 인스턴스가 없다

        // 원형은 오버라이드 모으기와 같은 하나다(`EditorDefaultObjectSubsystem::loadPrefabDefaultObject`). 형식은 프리팹이 알고 있어 JSON 프리팹도 같은 길이다.
        const GameObject* pCdo = editor::EditorSubsystem::getSubsystem<EditorDefaultObjectSubsystem>().loadPrefabDefaultObject( prefabPath );
        return pCdo != nullptr && EditorToolAssetCommandsInternal::revertComponentOverride( pInstance, pCdo, item );
    }

    bool EditorToolAssetCommands::applyPrefabOverridesToAsset( GameObject* pInstance )
    {
        const string prefabPath = EditorToolAssetCommandsInternal::findInstancePrefabPath( pInstance );
        return prefabPath.empty() == false && EditorInspectorCommands::applyToPrefab( pInstance, AssetID{ prefabPath } );
    }

    bool EditorToolAssetCommands::revertAllPrefabOverrides( GameObject* pInstance )
    {
        const string prefabPath = EditorToolAssetCommandsInternal::findInstancePrefabPath( pInstance );
        return prefabPath.empty() == false && EditorInspectorCommands::revertToPrefab( pInstance, prefabPath );
    }
} // namespace sw::editor

#include "EditorToolAssetCommands.cpp.gen.inl"
