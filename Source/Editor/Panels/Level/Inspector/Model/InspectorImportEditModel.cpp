#include "pch.h"

#include "Editor/Panels/Level/Inspector/Model/InspectorImportEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetImportPathFilter.h"
#include "Editor/Common/Asset/AssetImportPipeline.h"
#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct InspectorImportEditModelInternal
        {
            /** @brief 원본 @p assetID 의 서술 디스크 경로입니다. 에셋 id 가 아니면 빈 글입니다. */
            static DiskPath findMetaPath( string_view assetID )
            {
                const optional<DiskPath> diskPath = editor::getSubsystem<AssetPaths>().toDiskPath( assetID );
                return diskPath.has_value() ? AssetMeta::makePath( *diskPath ) : DiskPath{};
            }

            /** @brief 원본 @p assetID 의 디스크 자리입니다. 에셋 id 가 아니면 빈 경로입니다. */
            static AbsolutePath findSourcePath( string_view assetID )
            {
                const optional<DiskPath> diskPath = editor::getSubsystem<AssetPaths>().toDiskPath( assetID );
                return diskPath.has_value() ? FileUtil::toDiskPath( diskPath->str() ) : AbsolutePath{};
            }

            /**
             * @brief 칸에 친 글을 서술의 예외 값(JSON 값 하나)으로 바꿉니다. JSON 값이 아니면 문자열로 봅니다. 잘못된 UTF-8 이면 nullopt 입니다.
             * @details 물려받은 칸은 글을 따옴표 없이 보인다(`B8G8R8A8`). 같은 꼴로 친 `BC1` 이 거절되지 않게 여기서 따옴표를 씌운다.
             */
            static optional<string> makeOverrideText( string_view valueText )
            {
                JSONDocument value;
                if ( value.tryParse( valueText ) )
                    return string{ valueText };
                value.getRoot().setString( valueText );
                expected<string> quotedText = value.getRoot().dump();
                return quotedText.has_value() ? optional<string>{ std::move( *quotedText ) } : optional<string>{};
            }

            /** @brief 서술 글을 읽습니다. 없거나 읽지 못하면 false 입니다. */
            static bool readMetaText( string_view assetID, string& outText )
            {
                const DiskPath metaPath = findMetaPath( assetID );
                return metaPath.empty() == false && FileUtil::isRegularFile( metaPath ) && FileUtil::readTextFile( metaPath, outText ).has_value();
            }

            /** @brief 서술 글이 @p expectedText 그대로면 @p text 로 쓰고 그 원본을 다시 임포트합니다(원본 해시에 해석한 규칙이 들어 예외가 바뀐 원본만 다시 임포트된다). */
            static bool writeMetaText( string_view assetID, string_view expectedText, string_view text )
            {
                const DiskPath         metaPath = findMetaPath( assetID );
                const AssetWriteResult written  = metaPath.empty() ? AssetWriteResult::Failed : AssetWriter::replaceText( metaPath, AssetFileExpectation::existingText( expectedText ), text );
                if ( written == AssetWriteResult::Refused )
                    return false; // 문이 이미 알렸다
                if ( written == AssetWriteResult::Failed )
                {
                    SW_LOG_ERROR_ID( "InspectorImportEditModel.WriteFailed", "Import settings: could not write the .meta of '%#'", string{ assetID }.c_str() );
                    return false;
                }
                AssetHotReloadSubsystem* pHotReload = editor::findSubsystem<AssetHotReloadSubsystem>();
                if ( pHotReload != nullptr )
                    pHotReload->applySavedAsset( assetID );
                return true;
            }
        };
    } // namespace

    InspectorImportEditModel::SourceKind InspectorImportEditModel::findSourceKind( string_view assetID )
    {
        if ( AssetMeta::isSidecarPath( assetID ) )
            return SourceKind::None;
        // 원본 id(`raw/<x>/models/…`, 작업 도메인 사본은 `scratch/raw/…`)만 서술에 임포트 설정이 있다. 같은 이름의 결과 폴더(`<x>/models/`)는 원본이 아니다.
        if ( AssetImportPipeline::isUnderSourceFolder( assetID, ModelImporter::kImportFolder ) )
            return SourceKind::Model;
        if ( AssetImportPipeline::isUnderSourceFolder( assetID, TextureImporter::kImportFolder ) )
            return SourceKind::Texture;
        return SourceKind::None;
    }

    bool InspectorImportEditModel::refresh( string_view assetID )
    {
        // 인스펙터가 프레임마다 부른다 — 감시가 `Content/` 변경을 알리지 않았으면(번호가 같으면) 서술을 디스크에서 다시 읽지 않는다. 자기 쓰기는 `_metaText` 를 비워 다시 읽게 한다.
        const AssetHotReloadSubsystem* pHotReload = editor::findSubsystem<AssetHotReloadSubsystem>();
        const uint64                   serial     = pHotReload != nullptr ? pHotReload->getContentChangeSerial() : 0;
        const bool                     bSameFile  = _metaText.empty() == false && _assetID == assetID;
        const bool                     bSameRead  = pHotReload != nullptr && _seenContentSerial == serial;
        if ( bSameFile && bSameRead )
            return true;
        const SourceKind kind = findSourceKind( assetID );
        string           metaText;
        if ( kind == SourceKind::None || InspectorImportEditModelInternal::readMetaText( assetID, metaText ) == false )
        {
            _assetID.clear();
            _metaText.clear();
            _listRow.clear();
            _listMaterialSlot.clear();
            _kind = SourceKind::None;
            return false;
        }
        _seenContentSerial = serial;
        if ( _assetID == assetID && _metaText == metaText )
            return true;
        _assetID  = string{ assetID };
        _metaText = std::move( metaText );
        _kind     = kind;
        AssetMeta meta;
        if ( readMeta( meta ) == false )
        {
            _listRow.clear();
            _listMaterialSlot.clear();
            _ruleName.clear();
            _error = "The .meta of this asset cannot be read (see the log).";
            return true;
        }
        rebuild( meta._listImportOverride );
        rebuildMaterialSlots();
        return true;
    }

    string InspectorImportEditModel::resolve( const vector<AssetImportOverride>& listOverride, bool bFillRows )
    {
        if ( _kind == SourceKind::Model )
        {
            ModelImportConfig config;
            if ( config.loadFromFile( ModelImportConfig::makeDefaultConfigPath() ) == false )
                return "The model import rules cannot be read (see the log).";
            const ModelImportRuleMatch match = config.resolveRule( _assetID, listOverride );
            if ( bFillRows )
            {
                _ruleName = match._bMatched ? match._rule._name : string{};
                appendRows( *ModelImportRule::StaticType(), &match._rule, listOverride );
            }
            return match._error;
        }
        TextureImportConfig config;
        if ( config.loadFromFile( TextureImporter::makeDefaultImportConfigPath() ) == false )
            return "The texture import rules cannot be read (see the log).";
        const TextureImportRuleMatch match = config.resolveRule( _assetID, listOverride );
        if ( bFillRows )
        {
            _ruleName = match._bMatched ? string( getEnumName( match._rule._kind ) ) : string{}; // 텍스처는 서술이 선언한 쓰임이 규칙이다
            appendRows( *TextureImportRule::StaticType(), &match._rule, listOverride );
        }
        return match._error;
    }

    bool InspectorImportEditModel::readMeta( AssetMeta& outMeta ) const
    {
        return _kind != SourceKind::None && outMeta.parseXML( _metaText, _assetID ).has_value();
    }

    void InspectorImportEditModel::rebuild( const vector<AssetImportOverride>& listOverride )
    {
        _listRow.clear();
        _ruleName.clear();
        _error = resolve( listOverride, true );
    }

    void InspectorImportEditModel::appendRows( const TypeInfo& ruleType, const void* pRule, const vector<AssetImportOverride>& listOverride )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        for ( const PropertyInfo& prop : ruleType.getProperties() )
        {
            InspectorImportRow row;
            row._key = XMLFields::getAttributeName( prop );
            if ( AssetImportPathFilter::isSelectorKey( row._key ) )
                continue; // 규칙을 고르는 칸은 예외로 쓸 수 없어 표에도 보이지 않는다(임포터와 같은 판정)
            row._valueText = PropertySerializer::formatPropertyText( prop, ObjectAddress{ pRule }, context );
            _listRow.push_back( std::move( row ) );
        }
        // 예외 칸은 서술의 글 그대로 보인다(고칠 때 같은 꼴로 친다). 규칙 구조체에 칸이 없는 예외(틀린 키)는 줄을 더한다.
        for ( const AssetImportOverride& entry : listOverride )
        {
            InspectorImportRow* pRow = nullptr;
            for ( InspectorImportRow& row : _listRow )
            {
                if ( row._key == entry._key )
                    pRow = &row;
            }
            if ( pRow == nullptr )
            {
                _listRow.push_back( InspectorImportRow{ entry._key, string{}, 0 } );
                pRow = &_listRow.back();
            }
            pRow->_valueText = entry._value;
            pRow->_bOverride = SW_TRUE;
        }
    }

    bool InspectorImportEditModel::writeOverrides( const vector<AssetImportOverride>& listOverride, string_view undoLabel )
    {
        AssetMeta meta;
        if ( readMeta( meta ) == false )
            return false;
        // 임포터와 같은 해석으로 먼저 본다 — 모르는 키 · 틀린 값은 서술에 쓰지 않는다(쓰면 그 원본의 임포트가 진다).
        const string resolveError = resolve( listOverride, false );
        if ( resolveError.empty() == false )
        {
            _error = resolveError;
            return false;
        }
        meta._listImportOverride = listOverride;
        return writeMeta( meta, undoLabel );
    }

    bool InspectorImportEditModel::writeMeta( const AssetMeta& meta, string_view undoLabel )
    {
        const string beforeText = _metaText;
        const string afterText  = meta.toXML();
        if ( afterText == beforeText )
            return true;
        if ( InspectorImportEditModelInternal::writeMetaText( _assetID, beforeText, afterText ) == false )
            return false;
        // 씬이 아니라 에셋 서술의 편집이다. 작업 공간 스택에 두되 에셋 단계로 올려 씬 미저장을 바꾸지 않고, 플레이 중에 고쳐도 Stop 뒤에 되돌린다(`EditorTransaction::pushAssetText`).
        if ( editor::findSubsystem<CommandStack>() != nullptr )
        {
            EditorTransaction  transaction;
            const UndoAssetRef source = UndoAssetRef::capture( _assetID );
            transaction.pushAssetText<&InspectorImportEditModel::restoreMetaText>( source, beforeText, afterText, undoLabel );
        }
        _metaText.clear(); // 다음 `refresh` 가 쓴 서술로 다시 짓는다
        return true;
    }

    bool InspectorImportEditModel::setOverride( string_view key, string_view valueText )
    {
        AssetMeta meta;
        if ( readMeta( meta ) == false || AssetImportPathFilter::isSelectorKey( key ) )
            return false;
        const optional<string> overrideText = InspectorImportEditModelInternal::makeOverrideText( valueText );
        if ( overrideText.has_value() == false )
            return false;
        vector<AssetImportOverride> listOverride = meta._listImportOverride;
        bool                        bFound       = false;
        for ( AssetImportOverride& entry : listOverride )
        {
            if ( string_view{ entry._key } == key )
            {
                entry._value = *overrideText;
                bFound       = true;
            }
        }
        if ( bFound == false )
        {
            AssetImportOverride entry;
            entry._key   = string{ key };
            entry._value = *overrideText;
            listOverride.push_back( std::move( entry ) );
        }
        return writeOverrides( listOverride, "Edit Import Setting" );
    }

    bool InspectorImportEditModel::clearOverride( string_view key )
    {
        AssetMeta meta;
        if ( readMeta( meta ) == false )
            return false;
        vector<AssetImportOverride> listOverride = meta._listImportOverride;
        const size_t                countBefore  = listOverride.size();
        (void)VectorUtil::removeIf( listOverride, [key]( const AssetImportOverride& entry )
        { return string_view{ entry._key } == key; } ); // 지운 수는 아래 크기 비교가 본다
        if ( listOverride.size() == countBefore )
            return true;
        return writeOverrides( listOverride, "Revert Import Setting" );
    }

    void InspectorImportEditModel::rebuildMaterialSlots()
    {
        _listMaterialSlot.clear();
        if ( _kind != SourceKind::Model )
            return;
        const expected<vector<ModelMaterialSlot>> listSlot = ModelMaterialExtract::collectSlots( InspectorImportEditModelInternal::findSourcePath( _assetID ) );
        if ( listSlot.has_value() == false )
        {
            _error = toString( listSlot.error() );
            return;
        }
        _listMaterialSlot = *listSlot;
    }

    bool InspectorImportEditModel::extractMaterials()
    {
        if ( _kind != SourceKind::Model )
            return false;
        const expected<uint32> extracted = ModelMaterialExtract::extract( InspectorImportEditModelInternal::findSourcePath( _assetID ) );
        if ( extracted.has_value() == false )
        {
            _error = toString( extracted.error() );
            return false;
        }
        if ( *extracted == 0 )
            return true;
        // 서술의 리맵이 원본 해시에 섞여 이 원본만 다시 임포트되고, 슬롯이 손 머티리얼을 가리키게 된다.
        AssetHotReloadSubsystem* pHotReload = editor::findSubsystem<AssetHotReloadSubsystem>();
        if ( pHotReload != nullptr )
            pHotReload->applySavedAsset( _assetID );
        _metaText.clear(); // 다음 `refresh` 가 쓴 서술로 다시 짓는다
        return true;
    }

    bool InspectorImportEditModel::clearMaterialRemap( string_view slot )
    {
        AssetMeta meta;
        if ( _kind != SourceKind::Model || readMeta( meta ) == false )
            return false;
        const size_t countBefore = meta._listMaterialRemap.size();
        (void)VectorUtil::removeIf( meta._listMaterialRemap, [slot]( const AssetMaterialRemap& remap )
        { return slot.empty() || string_view{ remap._slot } == slot; } ); // 지운 수는 아래 크기 비교가 본다
        if ( meta._listMaterialRemap.size() == countBefore )
            return true;
        return writeMeta( meta, "Clear Material Remap" );
    }

    void InspectorImportEditModel::restoreMetaText( const UndoAssetRef& source, const string& expectedText, const string& metaText )
    {
        // 원본은 정체성으로 들었다 — 기록 뒤에 옮겼으면 새 자리의 서술을 쓰고, 지웠으면 쓰지 않는다(옛 자리에 되살리면 GUID 가 두 벌이다).
        const optional<string> assetID = source.resolve();
        if ( assetID.has_value() )
            (void)InspectorImportEditModelInternal::writeMetaText( *assetID, expectedText, metaText ); // 지면 오류 로그가 남는다 — 되돌리기 하나가 빠졌다
    }
} // namespace sw::editor
