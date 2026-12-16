#include "pch.h"

#include "Editor/Common/Asset/OutfitAtlasDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/Asset/EditorFileTransaction.h"
#include "Editor/Common/Asset/OutfitAtlasComposer.h"
#include "Editor/Common/Asset/Texture/RawImageData.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"

#include "Engine/Asset/Cook/CookRecord.h"
#include "Engine/Character/CharacterDataReader.h"
#include "Engine/Character/Fit/CharacterMeshUtil.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/CookCodeDigest.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Texture/TextureFormatFamily.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    namespace
    {
        struct OutfitAtlasBakerInternal
        {
            static OutfitAtlasMapDef readMap( const XMLNode& node, CharacterDataReader& reader )
            {
                OutfitAtlasMapDef outMap = reader.readProperties<OutfitAtlasMapDef>( node )._value; // 칸은 OutfitAtlasMapDef 의 PROPERTY — 오류는 읽개의 목록에 쌓인다
                for ( XMLNode child = node.findChild(); child; child = child.findNextSibling() )
                {
                    if ( child.isNamed( "Source" ) == false )
                    {
                        reader.reportUnknownElement( child );
                        continue;
                    }
                    OutfitAtlasSourceDef source = reader.readProperties<OutfitAtlasSourceDef>( child )._value;
                    outMap._listSource.push_back( std::move( source ) );
                }
                return outMap;
            }

            static OutfitAtlasDef readRoot( const XMLNode& root, CharacterDataReader& reader )
            {
                OutfitAtlasDef outDef = reader.readProperties<OutfitAtlasDef>( root )._value;
                for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
                {
                    if ( child.isNamed( "Part" ) )
                    {
                        OutfitAtlasPartDef part = reader.readProperties<OutfitAtlasPartDef>( child )._value;
                        outDef._listPart.push_back( std::move( part ) );
                    }
                    else if ( child.isNamed( "Map" ) )
                    {
                        outDef._listMap.push_back( readMap( child, reader ) );
                    }
                    else
                    {
                        reader.reportUnknownElement( child );
                    }
                }
                return outDef;
            }

            /** @brief 맵 이름이 옆 폴더의 파일 이름 하나로 쓸 수 있는 글이면 true 입니다(영숫자 · `_` · `-`). 구분자 · `.` 이 들면 파일이 옆 폴더 밖이나 하위 폴더로 간다. */
            static bool isMapFileName( string_view name )
            {
                if ( name.empty() )
                    return false;
                for ( const utf8 character : name )
                {
                    if ( CharUtil::isAlphaNumeric( character ) == false && CharUtil::isAnyOf( character, "_-" ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 의미를 봅니다 — 부품 · 텍스처 종류가 있고, 부품 이름은 겹치지 않으며, 종류마다 부품마다 텍스처가 정확히 하나씩이다.
             * @details 맵 이름은 소문자로 바꿔 파일 이름이 된다(`makeMapTexturePath`) — 대소문자만 다른 두 맵은 한 파일에 쓰므로 소문자 기준으로 유일해야 한다.
             *          개수만 맞추면 한 부품을 두 번 적고 다른 부품을 빠뜨린 맵을 받는다(빠진 부품은 빈 텍스처로 구워진다).
             */
            static void validateDef( const OutfitAtlasDef& def, CharacterDataReader& reader )
            {
                if ( def._listPart.empty() )
                    reader.addError( "Outfit.NoPart", "OutfitAtlas needs at least one Part" );
                if ( def._listMap.empty() )
                    reader.addError( "Outfit.NoMap", "OutfitAtlas needs at least one Map" );
                if ( def._size <= 0 || def._padding < 0 )
                    reader.addError( "Outfit.SizeInvalid", "OutfitAtlas size must be positive and padding 0 or more" );
                for ( size_t partIndex = 0; partIndex < def._listPart.size(); ++partIndex )
                {
                    for ( size_t otherIndex = 0; otherIndex < partIndex; ++otherIndex )
                    {
                        if ( def._listPart[otherIndex]._name != def._listPart[partIndex]._name )
                            continue;
                        fixed_string<constant::buffer::kMax256> errorText;
                        errorText.assignFormatTruncated( "부품 '%#' 이 두 번 적혀 있습니다", def._listPart[partIndex]._name.c_str() );
                        reader.addError( "Outfit.PartDuplicate", errorText );
                    }
                }
                for ( size_t mapIndex = 0; mapIndex < def._listMap.size(); ++mapIndex )
                {
                    const OutfitAtlasMapDef& map = def._listMap[mapIndex];
                    if ( isMapFileName( map._name.c_str() ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> errorText;
                        errorText.assignFormatTruncated( "맵 이름 '%#' 은 영숫자 · '_' · '-' 로만 적습니다(옆 폴더의 파일 이름이 된다)", map._name.c_str() );
                        reader.addError( "Outfit.MapNameInvalid", errorText );
                    }
                    for ( size_t otherIndex = 0; otherIndex < mapIndex; ++otherIndex )
                    {
                        if ( StringUtil::equals( def._listMap[otherIndex]._name.c_str(), map._name.c_str(), TextCase::IgnoreCase ) == false )
                            continue;
                        fixed_string<constant::buffer::kMax256> errorText;
                        errorText.assignFormatTruncated( "맵 '%#' 과 '%#' 은 소문자로 같은 파일 이름이 됩니다", def._listMap[otherIndex]._name.c_str(), map._name.c_str() );
                        reader.addError( "Outfit.MapNameDuplicate", errorText );
                    }
                    for ( const OutfitAtlasPartDef& part : def._listPart )
                    {
                        size_t sourceCount = 0;
                        for ( const OutfitAtlasSourceDef& source : map._listSource )
                        {
                            sourceCount += source._part == part._name ? 1u : 0u;
                        }
                        if ( sourceCount == 1 )
                            continue;
                        fixed_string<constant::buffer::kMax256> errorText;
                        errorText.assignFormatTruncated( "Map '%#' needs one Source for part '%#' (has %#)", map._name.c_str(), part._name.c_str(), static_cast<uint64>( sourceCount ) );
                        reader.addError( "Outfit.MapSourceCount", errorText );
                    }
                    for ( const OutfitAtlasSourceDef& source : map._listSource )
                    {
                        bool bKnown = false;
                        for ( const OutfitAtlasPartDef& part : def._listPart )
                        {
                            bKnown = bKnown || part._name == source._part;
                        }
                        if ( bKnown == false )
                        {
                            fixed_string<constant::buffer::kMax256> errorText;
                            errorText.assignFormatTruncated( "Map '%#' names unknown part '%#'", map._name.c_str(), source._part.c_str() );
                            reader.addError( "Outfit.MapPartUnknown", errorText );
                        }
                    }
                }
            }

            /** @brief 맵에서 부품의 텍스처 경로입니다. 없으면 빈 글입니다. */
            static const string& findTexture( const OutfitAtlasMapDef& map, const hashed_string& part )
            {
                static const string s_empty;
                for ( const OutfitAtlasSourceDef& source : map._listSource )
                {
                    if ( source._part == part && source._texture.isSet() )
                        return source._texture.get();
                }
                return s_empty;
            }

            /** @brief 병합한 메시를 `.mesh` 내용으로 옮깁니다(LOD 는 병합 결과에 없다). */
            static MeshAssetData makeAssetData( const Mesh& mesh )
            {
                MeshAssetData data;
                data._listVertex      = mesh.getCPUView().getVertices();
                data._listIndex       = mesh.getIndices();
                data._listSkinVertex  = mesh.getSkinVertices();
                data._listMorphTarget = mesh.getMorphTargets();
                data._listSection     = mesh.getSections();
                data._skinBinding     = mesh.getSkinBinding();
                return data;
            }

            /** @brief 맵 하나의 이미지를 모두 읽습니다(부품 순서). 읽지 못하면 까닭을 남기고 false 입니다. */
            [[nodiscard]] static bool loadImages( const AssetPaths& assetPaths, const OutfitAtlasDef& def, const OutfitAtlasMapDef& map, vector<RawImageData>& outListImage )
            {
                outListImage.clear();
                for ( const OutfitAtlasPartDef& part : def._listPart )
                {
                    const string&            texture = findTexture( map, part._name );
                    RawImageData             image;
                    const optional<DiskPath> textureFile = assetPaths.toDiskPath( texture );
                    const bool               bImageRead  = textureFile.has_value() && RawImageData::loadImage( *textureFile, image ) && image.isValid();
                    if ( bImageRead == false )
                    {
                        SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasMapTexture", "Outfit atlas map '%#': texture '%#' of part '%#' could not be read", map._name.c_str(), texture.c_str(), part._name.c_str() );
                        return false;
                    }
                    outListImage.push_back( std::move( image ) );
                }
                return true;
            }

            /**
             * @brief 부품 메시를 모두 디스크에서 읽습니다(부품 순서). 읽지 못하면 까닭을 남기고 false 입니다.
             * @details 메시 캐시(`MeshCache::acquire`)를 거치지 않는다 — 임포트 워커에서 돌고, 캐시의 살아 있는 메시는 같은 묶음에서 방금 다시 임포트한 부품보다 낡을 수 있어
             *          원본 해시(디스크 바이트)와 다른 기하로 구울 수 있다. 언리얼 DDC 빌드 · 유니티 ScriptedImporter 도 의존 에셋을 임포트 문맥에서 따로 읽는다.
             */
            [[nodiscard]] static bool loadPartMeshes( const OutfitAtlasDef& def, vector<shared_ptr<Mesh>>& outListMesh )
            {
                outListMesh.clear();
                for ( const OutfitAtlasPartDef& part : def._listPart )
                {
                    const AssetID    meshID{ part._mesh.path() };
                    MeshAssetData    data;
                    shared_ptr<Mesh> mesh = MeshAssetFormat::loadFromAsset( meshID, data ) ? Mesh::createFromAssetData( meshID, std::move( data ), MeshCPUAccess::Keep ) : nullptr;
                    if ( mesh == nullptr )
                    {
                        SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasPartMesh", "Outfit atlas part '%#': mesh '%#' could not be read", part._name.c_str(), part._mesh.c_str() );
                        return false;
                    }
                    outListMesh.push_back( std::move( mesh ) );
                }
                return true;
            }

            /** @brief 맵마다 이미지를 읽고, 첫 맵의 크기로 배치합니다. 다른 맵은 부품마다 같은 크기여야 합니다. */
            [[nodiscard]] static bool loadMapImagesAndPack( const AssetPaths& assetPaths, const OutfitAtlasDef& def, uint32 atlasSize, uint32 padding,
                                                            vector<vector<RawImageData>>& outListMapImage, vector<OutfitAtlasRect>& outListRect )
            {
                outListMapImage.clear();
                outListMapImage.resize( def._listMap.size() );
                vector<OutfitAtlasSource> listSource;
                for ( size_t mapIndex = 0; mapIndex < def._listMap.size(); ++mapIndex )
                {
                    if ( loadImages( assetPaths, def, def._listMap[mapIndex], outListMapImage[mapIndex] ) == false )
                        return false;
                    for ( size_t partIndex = 0; partIndex < def._listPart.size(); ++partIndex )
                    {
                        const RawImageData& image = outListMapImage[mapIndex][partIndex];
                        if ( mapIndex == 0 )
                        {
                            OutfitAtlasSource source;
                            source._part   = def._listPart[partIndex]._name;
                            source._width  = static_cast<uint32>( image._width );
                            source._height = static_cast<uint32>( image._height );
                            listSource.push_back( source );
                            continue;
                        }
                        const bool bSameSize = listSource[partIndex]._width == static_cast<uint32>( image._width ) && listSource[partIndex]._height == static_cast<uint32>( image._height );
                        if ( bSameSize == false )
                        {
                            SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasMapTexture2", "Outfit atlas map '%#': texture of part '%#' is %#x%# but the first map made it %#x%# - every map must share one layout",
                                             def._listMap[mapIndex]._name.c_str(), def._listPart[partIndex]._name.c_str(), image._width, image._height, listSource[partIndex]._width,
                                             listSource[partIndex]._height );
                            return false;
                        }
                    }
                }
                const expected<void> packed = OutfitAtlasLayout::pack( listSource, atlasSize, padding, outListRect );
                if ( packed.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasLayout", "Outfit atlas layout: %#", packed.error() );
                    return false;
                }
                return true;
            }

            /** @brief 부품 메시를 하나로 병합합니다 — 훅이 부품을 한 그룹(구간)으로 모으고 UV 를 배치대로 옮깁니다. 타일링 UV 가 있으면 false 입니다. */
            [[nodiscard]] static bool mergeParts( const OutfitAtlasDef& def, const vector<shared_ptr<Mesh>>& listMesh, uint32 atlasSize, const vector<OutfitAtlasRect>& listRect,
                                                  MeshMergeResult& outMerged )
            {
                const OutfitAtlasHooks hooks( def._group, atlasSize, listRect );
                vector<MeshMergePart>  listMergePart;
                for ( size_t partIndex = 0; partIndex < def._listPart.size(); ++partIndex )
                {
                    listMergePart.push_back( MeshMergePart{ def._listPart[partIndex]._name, hashed_string{}, listMesh[partIndex].get() } );
                }
                expected<MeshMergeResult> merged = CharacterMeshUtil::mergeMeshes( listMergePart, &hooks );
                if ( merged.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasMerge", "Outfit atlas merge: %#", merged.error() );
                    return false;
                }
                outMerged = std::move( *merged );
                if ( hooks.getClampedUVCount() > 0 )
                {
                    SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasUVsLie", "Outfit atlas: %# UVs lie outside 0..1 - tiled textures cannot be put into an atlas, nothing was written", hooks.getClampedUVCount() );
                    return false;
                }
                return true;
            }

            /**
             * @brief 맵 하나의 아틀라스 이미지를 합성합니다. 쓰기 직전에 맵마다 하나씩 만든다 — 모든 맵을 먼저 합성하면 맵 수만큼 아틀라스(한 변² × 4 바이트)를 함께 든다.
             * @details 도중에 실패해도 반쪽 결과가 남지 않는 것은 쓰기 트랜잭션(`writeOutputs`)이 맡는다.
             */
            [[nodiscard]] static bool composeAtlas( const OutfitAtlasDef& def, uint32 atlasSize, uint32 padding, const vector<RawImageData>& listImage, const vector<OutfitAtlasRect>& listRect,
                                                    vector<uint8>& outAtlas )
            {
                OutfitAtlasComposer::initialize( atlasSize, outAtlas );
                for ( size_t partIndex = 0; partIndex < def._listPart.size(); ++partIndex )
                {
                    const RawImageData&  image   = listImage[partIndex];
                    const expected<void> blitted = OutfitAtlasComposer::blit( atlasSize, listRect[partIndex], padding, image._bytes, static_cast<uint32>( image._width ),
                                                                              static_cast<uint32>( image._height ), outAtlas );
                    if ( blitted.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasCompose", "Outfit atlas compose: %#", blitted.error() );
                        return false;
                    }
                }
                return true;
            }

            /** @brief 병합 메시의 옆 폴더 파일(맵 아틀라스)을 이름 순서로 모읍니다. 폴더를 끝까지 훑지 못하면 false 입니다(훑기가 까닭을 남긴다). 폴더가 없으면 빈 목록으로 true 입니다. */
            [[nodiscard]] static bool collectSideFiles( const AbsolutePath& meshFile, vector<AbsolutePath>& outListPath )
            {
                const AbsolutePath sideFolder = meshFile.removeExtension();
                const bool         bListed    = FileUtil::isFolder( sideFolder ) == false || EditorContentScan::collectFiles( sideFolder, "", outListPath, ScanDepth::Recursive );
                VectorUtil::sort( outListPath );
                return bListed;
            }

            /**
             * @brief 아틀라스 텍스처와 병합한 메시를 디스크에 씁니다(`writeOutputs` 의 몸). 맵마다 아틀라스를 합성해 바로 쓰고 놓는다.
             * @details 맵마다 BC 본(`a.dds`)과 묶음마다 쿠킹 변형(`a.astc.dds` …)을 같은 이미지에서 굽는다. 아틀라스는 파일 원본이 없어 `--cook-texture-variants` 가 다시 만들 수 없고,
             *          옆 폴더 주인을 이 임포트 하나로 두어야 DDC · 결과 해시 · 고아 거두기가 변형까지 덮는다(유니티 플랫폼별 텍스처 설정도 그 에셋의 임포트가 굽는다).
             */
            [[nodiscard]] static bool writeFiles( const TextureImportConfig& textureConfig, const vector<TextureFormatFamily>& listCookFamily, const OutfitAtlasDef& def, uint32 atlasSize, uint32 padding,
                                                  const vector<vector<RawImageData>>& listMapImage, const vector<OutfitAtlasRect>& listRect, const MeshMergeResult& merged, const AbsolutePath& meshFile,
                                                  OutfitAtlasBakeResult& outResult )
            {
                AssetWriter writer;
                for ( size_t mapIndex = 0; mapIndex < def._listMap.size(); ++mapIndex )
                {
                    const OutfitAtlasMapDef& map  = def._listMap[mapIndex];
                    const TextureImportRule& rule = textureConfig.getKindRule( map._kind ); // 쓰임 값에는 곁 파일 칸이 없다(설정 로드가 거절한다) — 아틀라스에는 곁 파일이 없다
                    RawImageData             image;
                    if ( composeAtlas( def, atlasSize, padding, listMapImage[mapIndex], listRect, image._bytes ) == false )
                        return false;
                    image._width              = static_cast<int32>( atlasSize );
                    image._height             = static_cast<int32>( atlasSize );
                    image._sourceChannelCount = RawImageData::kChannelCount;
                    if ( rule._bDilateColor == SW_TRUE )
                        image.dilateTransparentColor(); // 파일 원본이면 읽기 단계(`importTexture`)가 하는 일이다
                    const AbsolutePath textureFile = OutfitAtlasDef::makeMapTexturePath( meshFile, map._name );
                    for ( const TextureFormatFamily& family : listCookFamily )
                    {
                        // 변형이 먼저다 — BC 본 굽기(`importTextureImage`)가 이미지에 스위즐을 얹는다.
                        const AbsolutePath     variantFile = FileUtil::toDiskPath( TextureFormatFamily::makeVariantPath( textureFile.str(), family._suffix ) );
                        const AssetWriteResult written     = writer.save( variantFile, [&]( const AbsolutePath& writable )
                            { return FileUtil::ensureParentFolderExists( writable ).has_value() && TextureImporter::cookTextureVariantImage( image, meshFile, writable, rule, family ); } );
                        if ( written == AssetWriteResult::Refused )
                            return false; // 문이 이미 알렸다
                        if ( written == AssetWriteResult::Failed )
                        {
                            SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasVariantCould", "Outfit atlas texture variant '%#' could not be written", variantFile.c_str() );
                            return false;
                        }
                    }
                    const AssetWriteResult written = writer.save( textureFile, [&]( const AbsolutePath& writable )
                    { return FileUtil::ensureParentFolderExists( writable ).has_value() && TextureImporter::importTextureImage( image, meshFile, writable, rule ); } );
                    if ( written == AssetWriteResult::Refused )
                        return false; // 문이 이미 알렸다
                    if ( written == AssetWriteResult::Failed )
                    {
                        SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasImageCould", "Outfit atlas texture '%#' could not be written", textureFile.c_str() );
                        return false;
                    }
                    outResult._listTexturePath.push_back( string( textureFile.str() ) );
                }
                const AssetWriteResult written = writer.save( meshFile, [&]( const AbsolutePath& writable )
                { return MeshAssetFormat::saveToFile( writable, makeAssetData( *merged._mesh ) ); } );
                if ( written == AssetWriteResult::Refused )
                    return false; // 문이 이미 알렸다
                if ( written == AssetWriteResult::Failed )
                {
                    SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasMeshCould", "Outfit atlas mesh '%#' could not be written", meshFile.c_str() );
                    return false;
                }
                return true;
            }

            /**
             * @brief 결과를 트랜잭션 하나로 씁니다. 옆 폴더의 앞 판은 저널 백업으로 옮겨 두고(정의에서 빠진 맵이 남지 않게) 새 판을 쓴다.
             * @details 도중에 지면 새로 쓴 것을 지우고 앞 판을 되돌린다(모델 임포트 `importModel` 과 같은 길). 앞 판을 먼저 지우고 쓰면 실패한 임포트가 결과를 비운 채 남는다.
             */
            [[nodiscard]] static bool writeOutputs( const TextureImportConfig& textureConfig, const vector<TextureFormatFamily>& listCookFamily, const OutfitAtlasDef& def, uint32 atlasSize, uint32 padding,
                                                    const vector<vector<RawImageData>>& listMapImage, const vector<OutfitAtlasRect>& listRect, const MeshMergeResult& merged, const AbsolutePath& meshFile,
                                                    OutfitAtlasBakeResult& outResult )
            {
                EditorFileTransaction transaction{ EditorFileTransaction::getDefaultJournalRoot(), "import outfit atlas" };
                if ( transaction.begin() == false )
                    return false;
                vector<AbsolutePath> listOldSide;
                // 옆 파일 목록이 모자라면 남은 앞 판 파일이 새 판에 섞인다 — 쓰지 않는다.
                bool bReady = collectSideFiles( meshFile, listOldSide ) && transaction.prepareOverwrite( meshFile );
                for ( size_t index = 0; bReady && index < listOldSide.size(); ++index )
                {
                    bReady = transaction.setAside( listOldSide[index] );
                }
                // 이제 옆 폴더의 것은 이번에 쓰는 것뿐이다 — 되돌리기가 그것을 지운다(죽은 뒤 기동의 되돌리기도).
                bReady            = bReady && transaction.recordFill( meshFile.removeExtension(), {} );
                const bool bWrote = bReady && writeFiles( textureConfig, listCookFamily, def, atlasSize, padding, listMapImage, listRect, merged, meshFile, outResult );
                return transaction.finish( bWrote ) == EditorFileTransaction::Finish::Committed; // 되돌리지 못한 것은 finish 가 알린다
            }

            /** @brief 정의의 판을 섞은 굽기 단계 값입니다. 규칙 글은 정의 글 그대로다 — 스탬프와 굽기 키가 같은 섞기에서 나온다. */
            static BakeStageList<OutfitAtlasDef> mixBakeStage( string_view defText, const uint64 hash ) { return BakeStageList<OutfitAtlasDef>::mixVersions( hash, defText ); }

            /** @brief 정의 파일을 읽습니다. 못 읽으면 까닭을 남기고 false 입니다. */
            [[nodiscard]] static bool readDefFile( const AbsolutePath& defFile, string_view assetPath, string& outText, OutfitAtlasDef& outDef )
            {
                return FileUtil::readTextFile( defFile, outText ).has_value() && OutfitAtlasDef::loadFromDetachedText( outText, assetPath, outDef );
            }

            /**
             * @class OutfitAtlasRawImporter
             * @brief 아틀라스 정의가 일괄 임포트에 답하는 것들입니다.
             * @details 결과는 병합 메시와 그 옆 폴더의 맵 DDS 뿐이라 결과 목록이 정의 없이 결과 자리만으로 나온다. 정의를 지우면 일괄 임포트의 고아 거두기(`removeOrphanedResult`)가
             *          메시 · DDS · 빈 옆 폴더를 지운다. 결과 글이 경로를 적지 않아 DDC 키에 에셋 경로를 넣지 않는다(`isImportedPathEmbedded` 기본값).
             */
            class OutfitAtlasRawImporter final : public IRawAssetImporter
            {
            public:
                OutfitAtlasRawImporter( const AssetPaths& assetPaths, const TextureImportConfig& textureConfig, const vector<TextureFormatFamily>& listCookFamily )
                    : _assetPaths{ assetPaths }
                    , _textureConfig{ textureConfig }
                    , _listCookFamily{ listCookFamily }
                {
                }

                string_view  getSourceFolderName() const override { return OutfitAtlasDef::kImportFolder; }
                string_view  getDigestHeader() const override { return "SWOUTFITATLASIMPORT 0"; }
                string_view  getImportedLabel() const override { return "아틀라스 메시"; }
                uint64       findCodeDigest() const override { return CookCodeDigest::find( CookerID::OutfitAtlasImport ); }
                bool         isSourceFile( string_view path ) const override { return StringUtil::endsWith( path, OutfitAtlasDef::kExtension ); }
                AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override { return OutfitAtlasDef::makeImportedPath( contentRoot, sourcePath ); }
                const utf8*  findUnsupportedReason( const AbsolutePath& sourcePath ) const override
                {
                    (void)sourcePath;
                    return nullptr;
                }

                uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view assetPath, AssetImportInputList& outInput ) const override
                {
                    string         defText;
                    OutfitAtlasDef def;
                    if ( readDefFile( sourcePath, assetPath, defText, def ) == false )
                        return 0;
                    Hasher hasher; // 메시 바이트 · 규칙 글은 길이를 앞에 두어 이웃 칸과 경계가 섞이지 않게 한다
                    for ( const OutfitAtlasPartDef& part : def._listPart )
                    {
                        vector<uint8> bytes;
                        if ( AssetIO::readBinaryAsset( AssetID{ part._mesh.path() }, ByteRange::whole(), bytes ) == false )
                        {
                            SW_LOG_ERROR_ID( "OutfitAtlasBaker.PartMeshUnreadable", "Outfit atlas '%#': part mesh '%#' could not be read - the import stamp cannot be computed", assetPath, part._mesh.c_str() );
                            return 0;
                        }
                        hasher.add( static_cast<uint64>( bytes.size() ) );
                        hasher.add( bytes.data(), bytes.size() );
                        outInput.addAsset( part._mesh.path() ); // 에셋 입력 — 부품 메시를 다시 임포트하면 감시 임포트가 이 정의를 다시 대조한다
                    }
                    for ( const OutfitAtlasMapDef& map : def._listMap )
                    {
                        // 규칙은 쓰임 이름이 아니라 내용으로 섞는다 — 설정에서 그 쓰임의 형식만 바꿔도 다시 굽는다.
                        hasher.add( TextureImporter::makeRuleText( _textureConfig.getKindRule( map._kind ) ), TextCase::Exact );
                        for ( const OutfitAtlasSourceDef& source : map._listSource )
                        {
                            const optional<DiskPath>     textureFile = source._texture.isSet() ? _assetPaths.toDiskPath( source._texture.get() ) : nullopt;
                            const optional<AbsolutePath> inputFile   = textureFile.has_value() ? AbsolutePath::tryMake( textureFile->str() ) : nullopt;
                            if ( inputFile.has_value() == false )
                                return 0; // 경로 풀기가 까닭을 남겼다
                            // 읽지 못한 입력을 0(없음)으로 섞으면 없던 입력과 같은 해시가 된다 — 원본을 읽지 못한 것(0)으로 돌린다.
                            const expected<uint64> inputHash = AssetImportDigestUtil::computeFileHash( *inputFile );
                            if ( inputHash.has_value() == false )
                            {
                                SW_LOG_ERROR_ID( "OutfitAtlasBaker.MapSourceUnreadable", "옷 아틀라스 '%#': 맵 원본 '%#' 을 읽지 못해 임포트 스탬프를 구하지 못했습니다: %#", assetPath, inputFile->str(), inputHash.error() );
                                return 0;
                            }
                            hasher.add( *inputHash );
                            outInput._listFile.push_back( *inputFile );
                        }
                    }
                    return mixBakeStage( defText, TextureImporter::mixCookFamiliesHash( hasher.finish(), _listCookFamily ) ).getHash();
                }

                void collectImportedFiles( const AbsolutePath& importedPath, vector<AbsolutePath>& outListPath ) const override
                {
                    // 메시가 없어도(손으로 지웠다) 남은 옆 폴더 파일은 이 원본의 결과다.
                    if ( FileUtil::isRegularFile( importedPath ) )
                        outListPath.push_back( importedPath );
                    vector<AbsolutePath> listSide;
                    (void)collectSideFiles( importedPath, listSide ); // 덜 훑은 목록은 훑기가 알리고 결과 해시가 달라져 다음 대조가 다시 굽는다
                    outListPath.insert( outListPath.end(), listSide.begin(), listSide.end() );
                }

                bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
                {
                    string         defText;
                    OutfitAtlasDef def;
                    if ( readDefFile( sourcePath, assetPath, defText, def ) == false )
                        return false;
                    OutfitAtlasBakeResult result;
                    return OutfitAtlasDef::bake( mixBakeStage( defText, 0 ).makeKey<OutfitAtlasDef>(), _assetPaths, _textureConfig, _listCookFamily, def, importedPath, result );
                }

            private:
                const AssetPaths&                  _assetPaths;
                const TextureImportConfig&         _textureConfig;
                const vector<TextureFormatFamily>& _listCookFamily;
            };

            /** @brief 텍스처 임포트 규칙을 읽습니다. 없거나 깨졌으면 로드가 오류를 남기고 false 다 — 기본 규칙으로 굽지 않는다(결과가 말없이 바뀐다). */
            [[nodiscard]] static bool loadTextureConfig( TextureImportConfig& outConfig ) { return outConfig.loadFromFile( TextureImporter::makeDefaultImportConfigPath() ); }

            /** @brief 글 입구와 에셋 입구가 찾은 루트를 읽고 검사합니다(`CharacterDataReader::loadStaged` 의 읽기 함수). */
            static void readLoaded( OutfitAtlasDef& staged, const XMLNode& root, CharacterDataReader& reader )
            {
                staged = readRoot( root, reader );
                validateDef( staged, reader );
            }
        };
    } // namespace

    bool OutfitAtlasDef::loadFromDetachedText( string_view xmlText, string_view sourceName, OutfitAtlasDef& outDef )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::fromDetachedText( xmlText, sourceName ), "OutfitAtlas", outDef, &OutfitAtlasBakerInternal::readLoaded );
    }

    bool OutfitAtlasDef::loadFromAsset( const AssetID& assetID, OutfitAtlasDef& outDef )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::fromAsset( assetID ), "OutfitAtlas", outDef, &OutfitAtlasBakerInternal::readLoaded );
    }

    AbsolutePath OutfitAtlasDef::makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& defFile )
    {
        if ( StringUtil::endsWith( defFile.str(), kExtension ) == false )
            return {};
        // 접미사가 두 마디(`.outfitatlas.xml`)라 한 마디를 먼저 뗀다 — 경로 바꾸기는 마지막 마디만 바꾼다.
        return AssetImportDigestUtil::makeImportedPath( contentRoot, defFile.removeExtension(), kImportFolder, MeshAssetFormat::kExtension );
    }

    bool OutfitAtlasDef::isRawDefPath( string_view path )
    {
        return StringUtil::endsWith( path, kExtension, TextCase::IgnoreCase ) && AssetImportDigestUtil::isUnderSourceFolder( path, kImportFolder );
    }

    AbsolutePath OutfitAtlasDef::makeMapTexturePath( const AbsolutePath& meshFile, const hashed_string& mapName )
    {
        StringBuilder<constant::buffer::kMax256> nameBuilder;
        nameBuilder.appendFormat( "%#%#", StringUtil::toLower( mapName.c_str() ), TextureImporter::kImportedExtension );
        return meshFile.removeExtension().join( nameBuilder.view() );
    }

    AssetImportSummary OutfitAtlasDef::importAllAtlases( const AssetPaths& assetPaths, const WriteMode mode )
    {
        TextureImportConfig         textureConfig{};
        vector<TextureFormatFamily> listCookFamily;
        if ( OutfitAtlasBakerInternal::loadTextureConfig( textureConfig ) == false || TextureFormatFamily::resolveEngineCookFamilies( listCookFamily ) == false )
            return AssetImportSummary::makeFailed( "OutfitAtlasDef: the texture import rules or the texture format table could not be read (see the log)" );
        const OutfitAtlasBakerInternal::OutfitAtlasRawImporter importer{ assetPaths, textureConfig, listCookFamily };
        const expected<DerivedDataCache>                       derivedDataCache = DerivedDataCache::open( DerivedDataBucket::Import );
        if ( derivedDataCache.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            problemBuilder.appendFormat( "DDC config: %#", derivedDataCache.error() );
            return AssetImportSummary::makeFailed( string( problemBuilder.view() ) );
        }
        return AssetImportDigestUtil::importAll( assetPaths.getRootFolderPath(), importer, mode, nullptr, *derivedDataCache );
    }

    void OutfitAtlasDef::importChangedSources( AssetSourceBatch& batch )
    {
        vector<AssetSourceBatchEntry> listEntry;
        for ( size_t itemIndex = 0; itemIndex < batch._listItem.size(); ++itemIndex )
        {
            AssetSourceBatchItem& item = batch._listItem[itemIndex];
            item._bRan                 = true;
            item._bHandled             = isRawDefPath( item._relativePath );
            if ( item._bHandled )
                listEntry.push_back( AssetSourceBatchEntry{ itemIndex, vector<string>{ item._relativePath } } );
        }
        TextureImportConfig         textureConfig{};
        vector<TextureFormatFamily> listCookFamily;
        // 엔진 설정은 프로세스 전역 칸이라 워커에서 읽는다. 없으면 굽지 않는다 — BC 본만 구우면 Android 가 말없이 BC 를 읽는다.
        const bool bConfigRead = listEntry.empty() == false && OutfitAtlasBakerInternal::loadTextureConfig( textureConfig ) && TextureFormatFamily::resolveEngineCookFamilies( listCookFamily );
        if ( bConfigRead == false )
            return;
        const OutfitAtlasBakerInternal::OutfitAtlasRawImporter importer{ batch._assetPaths, textureConfig, listCookFamily };
        AssetImportDigestUtil::importChangedSources( batch, listEntry, importer );
    }

    bool OutfitAtlasDef::bake( const BakeStageKey<OutfitAtlasDef>& /*key*/, const AssetPaths& assetPaths, const TextureImportConfig& textureConfig, const vector<TextureFormatFamily>& listCookFamily,
                               const OutfitAtlasDef& def, const AbsolutePath& meshFile, OutfitAtlasBakeResult& outResult )
    {
        using Internal       = OutfitAtlasBakerInternal;
        outResult            = OutfitAtlasBakeResult{};
        const bool bEmptyDef = def._listPart.empty() || def._listMap.empty();
        const bool bBadSize  = def._size <= 0 || def._padding < 0;
        if ( bEmptyDef || bBadSize )
        {
            SW_LOG_ERROR_ID( "OutfitAtlasBaker.OutfitAtlasDefEmpty", "Outfit atlas def is empty or has a bad size - nothing baked" );
            return false;
        }

        vector<shared_ptr<Mesh>> listMesh;
        if ( Internal::loadPartMeshes( def, listMesh ) == false )
            return false;

        const uint32                 atlasSize = static_cast<uint32>( def._size );
        const uint32                 padding   = static_cast<uint32>( def._padding );
        vector<vector<RawImageData>> listMapImage;
        vector<OutfitAtlasRect>      listRect;
        if ( Internal::loadMapImagesAndPack( assetPaths, def, atlasSize, padding, listMapImage, listRect ) == false )
            return false;

        MeshMergeResult merged;
        if ( Internal::mergeParts( def, listMesh, atlasSize, listRect, merged ) == false )
            return false;

        if ( Internal::writeOutputs( textureConfig, listCookFamily, def, atlasSize, padding, listMapImage, listRect, merged, meshFile, outResult ) == false )
            return false;
        outResult._partCount   = static_cast<uint32>( def._listPart.size() );
        outResult._vertexCount = merged._mesh->getVertexCount();
        outResult._meshPath    = meshFile.str();
        SW_LOG_INFO_ID( "OutfitAtlasBaker.OutfitAtlasBakedParts", "Outfit atlas baked: %# parts, %# vertices, %# image(s) at %#x%# -> %#", outResult._partCount, outResult._vertexCount,
                        static_cast<uint32>( outResult._listTexturePath.size() ), atlasSize, atlasSize, meshFile.c_str() );
        return true;
    }
} // namespace sw::editor
