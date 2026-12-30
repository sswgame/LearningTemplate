#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshImpostor.h"

#include "Core/File/PathUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

namespace sw
{
    namespace
    {
        /**
         * @struct MeshImpostorInternal
         * @brief 아틀라스 파일 경로의 도우미입니다.
         */
        struct MeshImpostorInternal
        {
            /** @brief 메시 경로의 옆 폴더 안 `<이름><접미사>` 경로입니다(`ModelImporter::makeImportedSideFolder` 와 같은 폴더). */
            static string makeSidePath( string_view meshPath, string_view suffix )
            {
                const string                             folder{ PathUtil::removeExtension( meshPath ) };
                const string                             stem{ PathUtil::removeExtension( PathUtil::getFileNamePart( meshPath ) ) };
                StringBuilder<constant::buffer::kMax512> path;
                path.appendFormat( "%#/%#%#", folder, stem, suffix );
                return path.toString();
            }

            /** @brief `.mesh` 의 아틀라스 한 장을 내는 곁 파일 규칙입니다. 규칙 하나가 파일 하나라 두 장은 두 규칙이다. 식생이 이 이름으로 텍스처를 걸어 참조 칸이 없다. */
            template <bool bAlbedo>
            static string makeAtlasCompanion( string_view assetID )
            {
                if ( StringUtil::endsWith( assetID, MeshAssetFormat::kExtension, TextCase::IgnoreCase ) == false )
                    return {};
                return bAlbedo ? MeshImpostor::makeAlbedoPath( assetID ) : MeshImpostor::makeNormalDepthPath( assetID );
            }
        };
    } // namespace

    bool MeshImpostor::isValid() const
    {
        const bool bFrames     = kMinFramesPerAxis <= _framesPerAxis && _framesPerAxis <= kMaxFramesPerAxis && _framesPerAxis % 2u == 0u;
        const bool bResolution = kMinFrameResolution <= _frameResolution && _frameResolution <= kMaxFrameResolution && MathUtil::isPowerOfTwo( _frameResolution );
        return bFrames && bResolution && getAtlasSize() <= kMaxAtlasSize && MathUtil::isFinite( _radius ) && _radius > 0.0f;
    }

    string MeshImpostor::makeAlbedoPath( string_view meshPath )
    {
        return MeshImpostorInternal::makeSidePath( meshPath, ".impostor_albedo.dds" );
    }

    string MeshImpostor::makeNormalDepthPath( string_view meshPath )
    {
        return MeshImpostorInternal::makeSidePath( meshPath, ".impostor_normal.dds" );
    }

    shared_ptr<Mesh> MeshImpostor::createCard() const
    {
        constexpr float32 arrCorner[4][3] = {
            {-1.0f, -1.0f, -1.0f},
            { 1.0f, -1.0f,  1.0f},
            { 1.0f,  1.0f, -1.0f},
            {-1.0f,  1.0f,  1.0f}
        };
        vector<MeshVertex> listVertex( 4 );
        for ( uint32 corner = 0; corner < 4; ++corner )
        {
            const float3 offset{ arrCorner[corner][0], arrCorner[corner][1], arrCorner[corner][2] };
            listVertex[corner] = MeshVertex::make( _center + offset * _radius, float3{ 0.0f, 0.0f, 1.0f }, float2{ offset._x * 0.5f + 0.5f, 0.5f - offset._y * 0.5f } );
        }
        shared_ptr<Mesh> card = Mesh::create( MeshCPUAccess::Keep );
        if ( card->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2, 0, 2, 3 } ) == false )
            card = nullptr;
        return card;
    }

    void MeshImpostor::applyMaterialParameters( MaterialInstance& material, string_view meshPath, const float4& linearTint ) const
    {
        material.setVectorParameter( kMaterialStandardProperties._tint.makeName(), linearTint );
        material.setVectorParameter( hashed_string( "_impostorSphere" ), float4{ _center._x, _center._y, _center._z, _radius } );
        material.setVectorParameter( hashed_string( "_impostorGrid" ),
                                     float4{ static_cast<float32>( _framesPerAxis ), MathUtil::log2( static_cast<float32>( _frameResolution ) ), 0.0f, 0.0f } );
        material.setTextureParameter( kMaterialStandardProperties._albedoMap.makeName(), makeAlbedoPath( meshPath ) );
        material.setTextureParameter( kMaterialStandardProperties._normalMap.makeName(), makeNormalDepthPath( meshPath ) );
    }

    bool MeshImpostor::selectByScreenSize( bool bShowingImpostor, float32 screenSize, float32 threshold, float32 hysteresis )
    {
        if ( threshold <= 0.0f )
            return false;
        if ( screenSize <= 0.0f )
            return bShowingImpostor;
        return screenSize < ( bShowingImpostor ? threshold * ( 1.0f + hysteresis ) : threshold );
    }

    SW_STATIC_REGISTRATION( AssetCompanionRule, MeshImpostorAlbedo, "MeshImpostorAlbedo", &MeshImpostorInternal::makeAtlasCompanion<true> );
    SW_STATIC_REGISTRATION( AssetCompanionRule, MeshImpostorNormalDepth, "MeshImpostorNormalDepth", &MeshImpostorInternal::makeAtlasCompanion<false> );
} // namespace sw
