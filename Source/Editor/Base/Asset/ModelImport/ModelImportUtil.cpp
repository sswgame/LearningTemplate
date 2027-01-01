/**
 * @file ModelImportUtil.cpp
 * @brief 모델 임포트 조각이 함께 쓰는 도우미를 구현합니다.
 */
#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Asset/AssetSourceLocator.h"
#include "Editor/Base/Asset/ModelImport/ModelImportGeometry.h"
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

namespace sw::editor
{
    namespace
    {
        /** @struct ModelImportUtilInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct ModelImportUtilInternal
        {
            static void* allocate( void*, cgltf_size size )
            {
                return Memory::allocate( size );
            }

            static void free( void*, void* pAddress )
            {
                if ( pAddress != nullptr )
                    Memory::free( pAddress );
            }

            /**
             * @brief cgltf 가 바깥 버퍼(`.bin`)를 여는 자리입니다 — 압축해 둔 원본도 풀리게 `AssetSourceLocator` 로 읽습니다.
             * @details cgltf 1.15 `cgltf_file_options::read` 의 계약(cgltf.h `cgltf_default_file_read`): `*pSize` 가 0 이면 전체, 아니면 그만큼 읽고 모자라면 io_error 다.
             *          버퍼는 메모리 옵션으로 잡는다 — 기본 `release` 가 같은 옵션의 `free_func` 로 푼다.
             */
            static cgltf_result readFile( const cgltf_memory_options* pMemory, const cgltf_file_options*, const char* pPath, cgltf_size* pSize, void** ppData )
            {
                const AbsolutePath path = FileUtil::toDiskPath( pPath );
                if ( FileUtil::isRegularFile( path ) == false )
                    return cgltf_result_file_not_found;
                vector<uint8> bytes;
                if ( AssetSourceLocator::readBytes( path, bytes ) == false )
                    return cgltf_result_io_error;
                const cgltf_size size = *pSize != 0 ? *pSize : bytes.size();
                if ( bytes.size() < size )
                    return cgltf_result_io_error;
                void* const pBuffer = pMemory->alloc_func( pMemory->user_data, size );
                if ( pBuffer == nullptr )
                    return cgltf_result_out_of_memory;
                Memory::copy( pBuffer, bytes.data(), size );
                *pSize  = size;
                *ppData = pBuffer;
                return cgltf_result_success;
            }

            /**
             * @brief 원본 @p sourcePath 가 든 원본 트리입니다 — 가장 가까운 `models`(`ModelImporter::kImportFolder`) 조상의 부모(`Content/common/raw`).
             *        그런 조상이 없으면 원본의 폴더다(`../` 를 받지 않는다).
             */
            static AbsolutePath findSourceTreeRoot( const AbsolutePath& sourcePath )
            {
                // 원본의 가장 가까운 `models` 조상의 부모다(`Content/<팩>/raw` · 붙인 작업 도메인의 그 자리). 원본이 가리키는 텍스처는 그 이웃 `textures/` 에 있다.
                // 뿌리 표 · 붙인 도메인을 묻지 않는다 — 이 판정은 워커(임포트 · 스탬프)에서 돌아 서비스를 찾지 않는다.
                AbsolutePath sourceFolder = sourcePath.getParent();
                for ( AbsolutePath folder = sourceFolder; folder.empty() == false; )
                {
                    const AbsolutePath parent = folder.getParent();
                    if ( StringUtil::equals( PathUtil::getFileNamePart( folder.str() ), ModelImporter::kImportFolder, TextCase::IgnoreCase ) )
                        return parent;
                    if ( parent.empty() || parent.isSamePath( folder ) )
                        break;
                    folder = parent;
                }
                return sourceFolder;
            }

            /** @brief 회전을 엔진 공간으로 바꿉니다. X 거울상에서는 회전축의 Y, Z 성분이 뒤집히므로 q = (x, -y, -z, w) 입니다. */
            static quaternion convertRotationToEngineSpace( const quaternion& value )
            {
                return quaternion{ value._x, -value._y, -value._z, value._w };
            }
        };
    } // namespace

    bool ModelImportUtil::isSourceModel( string_view path )
    {
        return AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.isImportSource( ModelImporter::kImportFolder, path );
    }

    cgltf_options ModelImportUtil::makeParams()
    {
        cgltf_options params{};
        params.memory.alloc_func = &ModelImportUtilInternal::allocate;
        params.memory.free_func  = &ModelImportUtilInternal::free;
        params.file.read         = &ModelImportUtilInternal::readFile;
        return params;
    }

    bool ModelImportUtil::isExternalURI( const utf8* pURI )
    {
        return pURI != nullptr && pURI[0] != '\0' && StringUtil::startsWith( pURI, "data:" ) == false;
    }

    AbsolutePath ModelImportUtil::resolveURI( const AbsolutePath& sourcePath, const utf8* pURI )
    {
        string decoded{ pURI };
        decoded.push_back( '\0' ); // cgltf 는 널로 끝나는 글을 제자리에서 푼다
        decoded.resize( cgltf_decode_uri( decoded.data() ) );
        // `../` 을 푼다. 원본 옆이 아닌 텍스처 원본 폴더의 이미지를 가리키는 glTF 가 있다(`join` 은 상위 탈출을 거절한다).
        const optional<AbsolutePath> path = AbsolutePath::tryResolve( decoded, sourcePath.getParent() );
        if ( path.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFURIUnresolved", "glTF '%#' 의 URI '%#' 를 경로로 풀지 못했습니다", sourcePath.str(), decoded );
            return {};
        }
        AbsolutePath resolved = FileUtil::makeCanonicalPath( *path ).value_or( *path );
        // 원본이 든 뿌리 밖(절대 경로 · 뿌리를 벗어난 `../` · 밖을 가리키는 링크)은 열지 않는다. 판정은 링크를 푼 실제 자리로 한다.
        const AbsolutePath root = ModelImportUtilInternal::findSourceTreeRoot( sourcePath );
        if ( FileUtil::isPathUnderFolder( root, resolved ) == false )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFURIOutsideSourceTree", "glTF '%#' 의 URI '%#' 가 원본 뿌리 '%#' 밖을 가리켜 열지 않습니다", sourcePath.str(), decoded, root.str() );
            return {};
        }
        return resolved;
    }

    bool ModelImportUtil::areBufferFilesConfined( const cgltf_data& data, const AbsolutePath& sourcePath )
    {
        for ( cgltf_size bufferIndex = 0; bufferIndex < data.buffers_count; ++bufferIndex )
        {
            const utf8* pURI = data.buffers[bufferIndex].uri;
            if ( isExternalURI( pURI ) && resolveURI( sourcePath, pURI ).empty() )
                return false; // resolveURI 가 까닭을 남겼다
        }
        return true;
    }

    uint64 ModelImportUtil::mixExternalFiles( const AbsolutePath& sourcePath, const vector<uint8>& listByte, uint64 hash, vector<AbsolutePath>& outListInput )
    {
        // 바깥 파일은 `"uri"` 칸으로만 가리킨다. 그 글자가 없는 원본(대개 GLB)은 문서를 다시 파싱하지 않는다 — 스탬프 대조가 원본마다 이 해시를 잰다.
        static constexpr string_view kURIKey = "\"uri\"";
        const string_view            text    = StringUtil::viewBytes( listByte );
        if ( text.find( kURIKey ) == string_view::npos )
            return Hasher{ hash }.finish(); // 섞을 파일이 없을 때 아래 길이 내는 값과 같다
        const cgltf_options params = makeParams();
        cgltf_data*         pData  = nullptr;
        if ( ModelImportGeometry::parseDocument( params, listByte, sourcePath.str(), pData ) != cgltf_result_success )
        {
            cgltf_free( pData );
            return hash; // 깨진 원본은 임포트가 오류로 알린다
        }
        const AbsolutePath contentRoot = EditorPaths::findContentRootOf( sourcePath ).value_or( AbsolutePath{} ); // 뿌리 밖 원본의 이미지는 텍스처 원본이 아니다(곁 파일로 섞는다)
        Hasher             hasher{ hash };
        const auto         mixFile = [&hasher, &outListInput]( const AbsolutePath& path )
        {
            if ( path.empty() == false )
                outListInput.push_back( path );
            vector<uint8> fileBytes;
            const bool    bRead    = FileUtil::exists( path ) && AssetSourceLocator::readBytes( path, fileBytes );
            const size_t  fileSize = bRead ? fileBytes.size() : 0; // 못 읽은 파일도 길이 0 을 넣어 파일마다 경계가 남는다
            hasher.add( static_cast<uint64>( fileSize ) );
            hasher.add( fileBytes.data(), fileSize );
        };
        for ( cgltf_size bufferIndex = 0; bufferIndex < pData->buffers_count; ++bufferIndex )
        {
            if ( isExternalURI( pData->buffers[bufferIndex].uri ) )
                mixFile( resolveURI( sourcePath, pData->buffers[bufferIndex].uri ) );
        }
        // 텍스처 원본 폴더 밖의 이미지는 텍스처 원본으로 꺼낸다. 자리 · 쓰임은 머티리얼 칸이 정하므로(`ModelImportMaterial::writeEmbeddedImage`) 바이트만 섞는다.
        for ( cgltf_size imageIndex = 0; imageIndex < pData->images_count; ++imageIndex )
        {
            if ( isExternalURI( pData->images[imageIndex].uri ) == false )
                continue; // 본문 안 이미지는 원본 바이트에 이미 들었다
            const AbsolutePath imagePath = resolveURI( sourcePath, pData->images[imageIndex].uri );
            // 텍스처 원본은 텍스처 임포트가 따라간다(`ModelImportMaterial::writePBRMaterialFile` 과 같은 판정). 채널을 다시 묶는 이미지는 이 임포트가 내용을 읽어 새로 쓰므로 섞는다.
            const bool bTextureSource = TextureImporter::makeImportedTexturePath( AssetPaths::toContentAssetID( contentRoot, imagePath.str() ) ).empty() == false;
            if ( bTextureSource && ModelImportMaterial::isPackedImage( *pData, pData->images[imageIndex] ) == false )
                continue;
            mixFile( imagePath );
        }
        cgltf_free( pData );
        return hasher.finish();
    }

    float3 ModelImportUtil::convertToEngineSpace( const float3& value )
    {
        return float3{ -value._x, value._y, value._z };
    }

    float4x4 ModelImportUtil::convertMatrixToEngineSpace( const float32 ( &arrColumnMajor )[kMatrixFloatCount] )
    {
        float4x4 matrix{ arrColumnMajor };
        matrix._12 = -matrix._12;
        matrix._13 = -matrix._13;
        matrix._14 = -matrix._14;
        matrix._21 = -matrix._21;
        matrix._31 = -matrix._31;
        matrix._41 = -matrix._41;
        return matrix;
    }

    BoneTransform ModelImportUtil::convertTransformToEngineSpace( const BoneTransform& value )
    {
        BoneTransform result{};
        result._translation = convertToEngineSpace( value._translation );
        result._rotation    = ModelImportUtilInternal::convertRotationToEngineSpace( value._rotation );
        result._scale       = value._scale;
        return result;
    }

    bool ModelImportUtil::readFloats( const cgltf_accessor* pAccessor, cgltf_size index, float32* pOutValue, cgltf_size count )
    {
        return pAccessor != nullptr && cgltf_accessor_read_float( pAccessor, index, pOutValue, count ) != 0;
    }

    bool ModelImportUtil::unpackFloats( const cgltf_accessor* pAccessor, cgltf_size componentCount, vector<float32>& outListValue )
    {
        outListValue.clear();
        if ( pAccessor == nullptr )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFAccessorMissing", "glTF accessor is missing" );
            return false;
        }
        if ( cgltf_num_components( pAccessor->type ) != componentCount )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFAccessorComponentsPer", "glTF accessor has %# components per element, expected %#", static_cast<uint32>( cgltf_num_components( pAccessor->type ) ),
                             static_cast<uint32>( componentCount ) );
            return false;
        }
        const cgltf_size floatCount = pAccessor->count * componentCount;
        outListValue.resize( floatCount );
        if ( floatCount > 0 && cgltf_accessor_unpack_floats( pAccessor, outListValue.data(), floatCount ) != floatCount )
        {
            SW_LOG_ERROR_ID( "ModelImporter.GlTFAccessorElementsCould", "glTF accessor (%# elements) could not be read", static_cast<uint32>( pAccessor->count ) );
            outListValue.clear();
            return false;
        }
        return true;
    }

    string ModelImportUtil::makeNameOrNumbered( const utf8* pName, string_view prefix, uint64 index )
    {
        if ( pName != nullptr && pName[0] != '\0' )
            return string( pName );
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "%#%#", prefix, index );
        return resultBuilder.toString();
    }

    string ModelImportUtil::makeNodeName( const cgltf_data& data, const cgltf_node& node )
    {
        return ModelImportUtil::makeNameOrNumbered( node.name, "node", static_cast<uint64>( &node - data.nodes ) );
    }

    string ModelImportUtil::makeMeshName( const cgltf_data& data, const cgltf_mesh& mesh )
    {
        return ModelImportUtil::makeNameOrNumbered( mesh.name, "mesh", static_cast<uint64>( &mesh - data.meshes ) );
    }

    string ModelImportUtil::makeFileStem( string_view name )
    {
        string stem;
        stem.reserve( name.size() );
        for ( const utf8 character : name )
        {
            const utf8 lower    = CharUtil::toLower( character );
            const bool bAllowed = CharUtil::isIdentifierChar( lower ) || CharUtil::isAnyOf( lower, "-." );
            stem += bAllowed ? lower : '_';
        }
        if ( stem.empty() )
            stem = string( "unnamed" );
        return stem;
    }

    AbsolutePath ModelImportUtil::makeSidePath( const AbsolutePath& sideFolder, string_view stem, string_view extension )
    {
        string fileName( stem );
        fileName.append( extension );
        return sideFolder.join( fileName );
    }

    string ModelImportUtil::makeUniqueStem( string_view baseStem, unordered_set<string>& inoutUniqueUsedStem )
    {
        // 파일 이름이라 대소문자를 접어 견준다(Windows 에서 `A` 와 `a` 는 한 파일이다).
        const auto isTaken = [&inoutUniqueUsedStem]( string_view candidate )
        { return inoutUniqueUsedStem.count( StringUtil::toLower( candidate ) ) != 0; };
        const string stem = isTaken( baseStem ) ? EditorNaming::makeNumbered( baseStem, "_", 1, isTaken ) : string{ baseStem };
        inoutUniqueUsedStem.insert( StringUtil::toLower( stem ) );
        return stem;
    }

    hashed_string ModelImportUtil::makeMorphTargetName( const cgltf_mesh* pMesh, cgltf_size targetIndex )
    {
        const bool bHasMorphTargetName = pMesh != nullptr && targetIndex < pMesh->target_names_count && pMesh->target_names[targetIndex] != nullptr;
        if ( bHasMorphTargetName )
            return hashed_string( pMesh->target_names[targetIndex] );
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "target%#", static_cast<uint64>( targetIndex ) );
        return hashed_string( textBuilder.toString() );
    }

    string ModelImportUtil::formatMaterialNumber( float32 value )
    {
        utf8 arrText[constant::buffer::kMax32]{};
        if ( formatstring( arrText, sizeof( arrText ), "%.6g", static_cast<float64>( value ) + 0.0 ).isTruncated() )
            SW_LOW_LEVEL_FATAL( "number text does not fit %u bytes", static_cast<uint32>( sizeof( arrText ) ) );
        return string( arrText );
    }

    string ModelImportUtil::formatMaterialColor( const float4& color )
    {
        StringBuilder<constant::buffer::kMax128> colorBuilder;
        colorBuilder.appendFormat( "%# %# %# %#", formatMaterialNumber( color._x ), formatMaterialNumber( color._y ), formatMaterialNumber( color._z ), formatMaterialNumber( color._w ) );
        return colorBuilder.toString();
    }
} // namespace sw::editor
