#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelMaterialExtract.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Asset/AssetImportPathFilter.h"
#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"

namespace sw::editor
{
    namespace
    {
        struct ModelMaterialExtractInternal
        {
            /** @brief 꺼내기 하나에서 쓸 손 머티리얼 한 벌입니다. */
            struct PendingMaterial
            {
                string       _slot;
                AbsolutePath _path;
                string       _text;
            };

            /** @brief 모델 원본 @p sourcePath 의 임포트 옆 폴더입니다. 모델 원본 자리가 아니면 빈 경로입니다. */
            static AbsolutePath findSideFolder( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath )
            {
                const AbsolutePath meshPath = ModelImporter::makeImportedModelPath( contentRoot, sourcePath );
                return meshPath.empty() ? AbsolutePath{} : ModelImporter::makeImportedSideFolder( meshPath );
            }

            /** @brief 서술 @p meta 에서 슬롯 @p slot 의 리맵 줄입니다. 없으면 nullptr 입니다. */
            static const AssetMaterialRemap* findRemap( const AssetMeta& meta, string_view slot )
            {
                for ( const AssetMaterialRemap& remap : meta._listMaterialRemap )
                {
                    if ( string_view{ remap._slot } == slot )
                        return &remap;
                }
                return nullptr;
            }

            /** @brief 원본 서술의 글과 읽은 값입니다. 리맵을 적을 곳이라 없으면 오류다. */
            static expected<void> readMeta( const AbsolutePath& sourcePath, string& outText, AssetMeta& outMeta )
            {
                const AbsolutePath metaPath = AssetMeta::makePath( sourcePath );
                if ( FileUtil::readTextFile( metaPath, outText ).has_value() == false )
                    return unexpected( Error{ Error::Type::NotFound, "the model source has no readable .meta to record the material remap in", metaPath.str() } );
                if ( outMeta.parseXML( outText, metaPath.str() ).has_value() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the .meta of the model source cannot be read", metaPath.str() } );
                return {};
            }

            /** @brief 슬롯 머티리얼 @p slotPath 의 글에서 이름만 @p name 으로 바꾼 손 머티리얼 글입니다. 값 · 부모(견본)는 그대로 둔다. */
            static expected<string> makeExtractedText( const AbsolutePath& slotPath, string_view name )
            {
                string      text;
                XMLDocument document;
                if ( FileUtil::readTextFile( slotPath, text ).has_value() == false || document.parse( text ) == false )
                    return unexpected( Error{ Error::Type::NotFound, "the generated material of a slot cannot be read - reimport the model first", slotPath.str() } );
                const XMLNode root = document.getRoot( "MaterialDef" );
                if ( root.isValid() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the generated material of a slot is not a MaterialDef", slotPath.str() } );
                MaterialXML::writeName( root, name );
                return document.saveToString();
            }
        };
    } // namespace

    expected<vector<ModelMaterialSlot>> ModelMaterialExtract::collectSlots( const AbsolutePath& sourcePath )
    {
        using Internal                           = ModelMaterialExtractInternal;
        const optional<AbsolutePath> contentRoot = EditorPaths::findContentRootOf( sourcePath );
        const AbsolutePath           sideFolder  = contentRoot.has_value() ? Internal::findSideFolder( *contentRoot, sourcePath ) : AbsolutePath{};
        if ( sideFolder.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "not a model source (no models/ folder under a source root)", sourcePath.str() } );
        AssetMeta meta;
        if ( AssetImportPathFilter::readSourceMeta( sourcePath, meta ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the .meta of the model source cannot be read", sourcePath.str() } );

        const AbsolutePath   slotFolder = ModelImporter::makeImportedFormatFolder( sideFolder, ".material" );
        vector<AbsolutePath> listSlotPath;
        if ( FileUtil::isFolder( slotFolder ) && EditorContentScan::collectFiles( slotFolder, ".material", listSlotPath, ScanDepth::TopOnly ) == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "the material folder of the model could not be listed", slotFolder.str() } );
        expected<vector<ModelMaterialSlot>> listSlot{ std::in_place };
        for ( const AbsolutePath& slotPath : listSlotPath )
        {
            const string              slot{ PathUtil::removeExtension( PathUtil::getFileNamePart( slotPath.str() ) ) };
            const AssetMaterialRemap* pRemap = Internal::findRemap( meta, slot );
            if ( ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules().hasOwnIdentity( slotPath, AssetPaths::toContentAssetID( *contentRoot, slotPath.str() ) ) )
                continue; // 사람이 둔 머티리얼이다
            listSlot->push_back( ModelMaterialSlot{ slot, pRemap != nullptr ? pRemap->_material : string{} } );
        }
        // 모델에서 사라진 슬롯의 리맵도 보인다 — 남은 줄을 지울 수 있게.
        for ( const AssetMaterialRemap& remap : meta._listMaterialRemap )
        {
            (void)VectorUtil::addUniqueBy<&ModelMaterialSlot::_slot>( *listSlot, ModelMaterialSlot{ remap._slot, remap._material } );
        }
        VectorUtil::sort( *listSlot, []( const ModelMaterialSlot& left, const ModelMaterialSlot& right )
        { return left._slot < right._slot; } );
        return listSlot;
    }

    AbsolutePath ModelMaterialExtract::makeExtractPath( const AbsolutePath& sourcePath, string_view slot )
    {
        const optional<AbsolutePath>                         contentRoot = EditorPaths::findContentRootOf( sourcePath );
        const optional<AssetImportPipeline::AssetSourcePath> site        = contentRoot.has_value() ? AssetImportPipeline::findSourcePath( *contentRoot, sourcePath, ModelImporter::kImportFolder ) : nullopt;
        if ( site.has_value() == false || slot.empty() )
            return {};
        // 주인 폴더 하나에 모으므로 모델 상대 경로를 이름에 넣어 다른 모델의 같은 슬롯과 갈린다(유니티는 모델 곁 Materials 폴더에 슬롯 이름으로 꺼낸다).
        StringBuilder<constant::buffer::kMax256> stem;
        stem.appendFormat( "%#_%#", PathUtil::removeExtension( site->_relativePath ), slot );
        StringBuilder<constant::buffer::kMax256> fileName;
        fileName.appendFormat( "%#.material", ModelImportUtil::makeFileStem( stem.view() ) );
        return ModelImporter::makeImportedFormatFolder( site->makeOutputDomainFolder().join( ModelImporter::kImportFolder ), ".material" ).join( fileName.view() );
    }

    expected<uint32> ModelMaterialExtract::extract( const AbsolutePath& sourcePath )
    {
        using Internal                                     = ModelMaterialExtractInternal;
        const expected<vector<ModelMaterialSlot>> listSlot = collectSlots( sourcePath );
        if ( listSlot.has_value() == false )
            return unexpected( listSlot.error() );
        string               metaText;
        AssetMeta            meta;
        const expected<void> read = Internal::readMeta( sourcePath, metaText, meta );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const AbsolutePath contentRoot = EditorPaths::findContentRootOf( sourcePath ).value_or( AbsolutePath{} ); // 슬롯을 모았으니 있다
        const AbsolutePath sideFolder  = Internal::findSideFolder( contentRoot, sourcePath );

        // 쓰기 전에 모두 본다. 대상이 하나라도 있으면 아무것도 쓰지 않는다(손 파일을 덮지 않고, 반쯤 꺼낸 상태를 남기지 않는다).
        vector<Internal::PendingMaterial> listPending;
        for ( const ModelMaterialSlot& slot : *listSlot )
        {
            if ( slot._material.empty() == false )
                continue; // 이미 리맵한 슬롯
            Internal::PendingMaterial pending;
            pending._slot = slot._slot;
            pending._path = makeExtractPath( sourcePath, slot._slot );
            if ( pending._path.empty() )
                return unexpected( Error{ Error::Type::InvalidArgument, "the model source has no owner folder for extracted materials", sourcePath.str() } );
            const bool bTaken = FileUtil::exists( pending._path ) || ContainerUtil::containsIf( listPending, [&pending]( const Internal::PendingMaterial& other )
            { return other._path == pending._path; } );
            if ( bTaken )
                return unexpected( Error{ Error::Type::AlreadyExists, "an extracted material is already there - move or rename it first", pending._path.str() } );
            const string_view      name = PathUtil::removeExtension( PathUtil::getFileNamePart( pending._path.str() ) );
            const expected<string> text = Internal::makeExtractedText( ModelImportMaterial::makeSlotPath( sideFolder, slot._slot ), name );
            if ( text.has_value() == false )
                return unexpected( text.error() );
            pending._text = *text;
            listPending.push_back( std::move( pending ) );
        }
        if ( listPending.empty() )
            return uint32{ 0 };

        // 새 파일과 서술을 한 저널로 묶는다 — 도중에 지면(새 머티리얼 · `.meta` 쓰기 · 서술 비교 쓰기) 만든 파일을 지우고 서술을 되돌린다. 프로세스가 죽으면 다음 기동이 되돌린다.
        EditorFileTransaction transaction{ EditorFileTransaction::getDefaultJournalRoot(), "extract materials" };
        if ( transaction.begin() == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "the file journal for extracting materials could not be opened", sourcePath.str() } );
        const AssetIdentityRules& rules    = ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules();
        bool                      bWritten = true;
        for ( size_t index = 0; bWritten && index < listPending.size(); ++index )
        {
            const Internal::PendingMaterial& pending = listPending[index];
            const string                     assetID = AssetPaths::toContentAssetID( contentRoot, pending._path.str() );
            bWritten                                 = transaction.setAside( pending._path ) && transaction.setAside( AssetMeta::makePath( pending._path ) ) &&
                                                       FileUtil::ensureParentFolderExists( pending._path ).has_value() && rules.writeAssetText( pending._path, assetID, pending._text );
            const optional<AssetGUID> guid           = bWritten ? rules.readIdentity( pending._path, assetID ) : nullopt;
            bWritten                                 = guid.has_value();
            if ( bWritten )
            {
                AssetMaterialRemap remap;
                remap._slot     = pending._slot;
                remap._material = AssetIndex::makeReferenceText( *guid );
                meta._listMaterialRemap.push_back( std::move( remap ) );
            }
        }
        const AbsolutePath metaPath = AssetMeta::makePath( sourcePath );
        bWritten                    = bWritten && transaction.prepareOverwrite( metaPath ) && AssetWriter::replaceText( metaPath, AssetWriter::FileExpectation::existingText( metaText ), meta.toXML() ) == AssetWriteResult::Written;
        if ( bWritten && transaction.commit() )
            return static_cast<uint32>( listPending.size() );
        if ( transaction.isOpen() )
            (void)transaction.rollback(); // 되돌리지 못한 것은 rollback 이 알리고 저널이 남는다
        return unexpected( Error{ Error::Type::ExternalFailure, "extracting the materials failed and was rolled back (see the log)", sourcePath.str() } );
    }
} // namespace sw::editor
