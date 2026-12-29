#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace
    {
        /** @brief 쿠킹본 머리의 플래그 비트입니다. */
        ENUM()
        enum class VertexAnimationFileFlag : uint32
        {
            None       = 0,
            Loop       = 1u << 0,
            AnchorRoot = 1u << 1
        };

        struct MeshVertexAnimationInternal
        {
            /** @brief 쿠킹본 헤더 크기입니다. */
            static constexpr size_t kHeaderSize = 52;
        };
    } // namespace

    bool MeshVertexAnimation::quantize( const vector<float3>& listPosition, const vector<float3>& listNormal )
    {
        const size_t elementCount = static_cast<size_t>( _frameCount ) * _vertexCount;
        _listFrameVertex.clear();
        const bool bSizeMismatch = listPosition.size() != elementCount || listNormal.size() != elementCount;
        if ( elementCount == 0 || bSizeMismatch )
        {
            SW_LOG_ERROR_ID( "MeshVertexAnimation.VertexAnimationQuantizeExpected", "Vertex animation quantize: expected %# elements, got %# positions and %# normals", elementCount, listPosition.size(), listNormal.size() );
            *this = MeshVertexAnimation{}; // 짓기다(읽기가 아님). 부르는 쪽이 이미 바꾼 프레임 수를 남기면 비어 보이지 않은 채 빈 표를 읽는다.
            return false;
        }
        AABB bounds = AABB::empty();
        for ( const float3& position : listPosition )
        {
            bounds = bounds.unionWith( position );
        }
        _boundsCenter     = bounds.getCenter();
        _boundsHalfExtent = bounds.getExtents();
        // 한 축의 크기가 0 이면 정규화 값은 0 이고 풀면 중심이다(0 으로 나누지 않는다).
        const float32 invX = _boundsHalfExtent._x > 0.0f ? 1.0f / _boundsHalfExtent._x : 0.0f;
        const float32 invY = _boundsHalfExtent._y > 0.0f ? 1.0f / _boundsHalfExtent._y : 0.0f;
        const float32 invZ = _boundsHalfExtent._z > 0.0f ? 1.0f / _boundsHalfExtent._z : 0.0f;
        _listFrameVertex.resize( elementCount );
        for ( size_t index = 0; index < elementCount; ++index )
        {
            const float3&               position = listPosition[index];
            const OctahedralNormal      octant   = OctahedralNormal::fromNormal( listNormal[index] );
            MeshVertexAnimationElement& element  = _listFrameVertex[index];
            element._x                           = snorm16::fromFloat( ( position._x - _boundsCenter._x ) * invX ).getRaw();
            element._y                           = snorm16::fromFloat( ( position._y - _boundsCenter._y ) * invY ).getRaw();
            element._z                           = snorm16::fromFloat( ( position._z - _boundsCenter._z ) * invZ ).getRaw();
            element._normalU                     = snorm8::fromFloat( octant._u.toFloat() ).getRaw();
            element._normalV                     = snorm8::fromFloat( octant._v.toFloat() ).getRaw();
        }
        _contentID = IdentityToken::make();
        return true;
    }

    float3 MeshVertexAnimation::unpackPosition( const MeshVertexAnimationElement& element ) const
    {
        return float3{ _boundsCenter._x + _boundsHalfExtent._x * snorm16::fromRaw( element._x ).toFloat(),
                       _boundsCenter._y + _boundsHalfExtent._y * snorm16::fromRaw( element._y ).toFloat(),
                       _boundsCenter._z + _boundsHalfExtent._z * snorm16::fromRaw( element._z ).toFloat() };
    }

    float3 MeshVertexAnimation::unpackNormal( const MeshVertexAnimationElement& element )
    {
        return OctahedralNormal::decodeOctant( snorm8::fromRaw( element._normalU ).toFloat(), snorm8::fromRaw( element._normalV ).toFloat() );
    }

    float3 MeshVertexAnimation::samplePosition( float32 time, uint32 vertexIndex ) const
    {
        if ( isEmpty() || vertexIndex >= _vertexCount )
            return float3{};
        const shadermath::VertexAnimationFrame frame  = shadermath::VertexAnimationMath::computeFrame( time, _framesPerSecond, _frameCount, _loopMode == LoopMode::Loop );
        const float3                           first  = unpackPosition( _listFrameVertex[static_cast<size_t>( frame._first ) * _vertexCount + vertexIndex] );
        const float3                           second = unpackPosition( _listFrameVertex[static_cast<size_t>( frame._second ) * _vertexCount + vertexIndex] );
        return first + ( second - first ) * frame._alpha;
    }

    void MeshVertexAnimation::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        outBytes.reserve( MeshVertexAnimationInternal::kHeaderSize + _listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
        kFormat.write( outBytes );
        VertexAnimationFileFlag flags = _loopMode == LoopMode::Loop ? VertexAnimationFileFlag::Loop : VertexAnimationFileFlag::None;
        if ( _bAnchorRootMotion == SW_TRUE )
            flags = EnumUtil::setFlag( flags, VertexAnimationFileFlag::AnchorRoot );
        ByteOrderCodec::appendUint32( outBytes, _frameCount );
        ByteOrderCodec::appendUint32( outBytes, _vertexCount );
        ByteOrderCodec::appendFloat32( outBytes, _framesPerSecond );
        ByteOrderCodec::appendFloat32( outBytes, _duration.toSecondsFloat32() ); // 파일은 float 초다
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( flags ) );
        ByteWriter writer{ outBytes };
        writer.writeFloat3( _boundsCenter );
        writer.writeFloat3( _boundsHalfExtent );
        const size_t offset = outBytes.size();
        outBytes.resize( offset + _listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
        if ( _listFrameVertex.empty() == false )
            Memory::copy( outBytes.data() + offset, _listFrameVertex.data(), _listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
    }

    bool MeshVertexAnimation::readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel )
    {
        // 지역 값에 읽고 끝에서 모든 칸을 옮긴다. 진 다시 읽기는 쓰던 표를 남긴다.
        ByteReader reader{ pData, pData != nullptr ? byteCount : 0 };
        if ( kFormat.read( reader, sourceLabel, MeshVertexAnimationInternal::kHeaderSize ) == false )
            return false;
        const uint32                  frameCount       = reader.readUint32();
        const uint32                  vertexCount      = reader.readUint32();
        const float32                 frameRate        = reader.readFloat32(); // NaN 은 `<= 0` 을 지나 샘플링에서 미정의 정수 변환이 된다 — 읽기가 거절한다.
        const float32                 duration         = reader.readFloat32();
        const VertexAnimationFileFlag flags            = static_cast<VertexAnimationFileFlag>( reader.readUint32() );
        const float3                  boundsCenter     = reader.readFloat3();
        const float3                  boundsHalfExtent = reader.readFloat3();
        // 원소 수는 나눠서 맞춘다(`readPodList`) — 곱하면 2^30 프레임 × 2^31 정점이 0 바이트로 넘쳐 머리만 있는 파일이 통과하고 거대한 표를 잡는다.
        Duration                           parsedDuration{};
        const bool                         bReadable = reader.hasFailed() == false && frameCount > 0 && vertexCount > 0 && frameRate > 0.0f && duration >= 0.0f &&
                                                       Duration::fromKeyUnit( duration, constant::time::kNanosecondsPerSecond, parsedDuration );
        vector<MeshVertexAnimationElement> listFrameVertex;
        const bool                         bMalformedVertexAnimation = bReadable == false || reader.readPodList( listFrameVertex, static_cast<uint64>( frameCount ) * vertexCount ) == false || reader.isFullyRead() == false;
        if ( bMalformedVertexAnimation )
        {
            SW_LOG_ERROR_ID( "MeshVertexAnimation.VertexAnimationMalformedFrames", "Vertex animation '%#' is malformed (%# frames x %# vertices, %# bytes)", sourceLabel, frameCount, vertexCount, byteCount );
            return false;
        }
        _listFrameVertex   = std::move( listFrameVertex );
        _boundsCenter      = boundsCenter;
        _boundsHalfExtent  = boundsHalfExtent;
        _frameCount        = frameCount;
        _vertexCount       = vertexCount;
        _framesPerSecond   = frameRate;
        _duration          = parsedDuration;
        _loopMode          = EnumUtil::hasAnyFlag( flags, VertexAnimationFileFlag::Loop ) ? LoopMode::Loop : LoopMode::Once;
        _bAnchorRootMotion = EnumUtil::hasAnyFlag( flags, VertexAnimationFileFlag::AnchorRoot ) ? SW_TRUE : SW_FALSE;
        _contentID         = IdentityToken::make();
        return true;
    }

    bool MeshVertexAnimation::saveToFile( const AbsolutePath& absPath ) const
    {
        vector<uint8> bytes;
        makeBytes( bytes );
        return FileUtil::writeFile( absPath, bytes ).has_value();
    }

    bool MeshVertexAnimation::loadFromAsset( const AssetID& assetID )
    {
        return AssetIO::readWholeBinaryAsset( assetID, "정점 애니메이션", [this, &assetID]( const vector<uint8>& bytes )
        { return readFromBytes( bytes.data(), bytes.size(), assetID.view() ); } );
    }

    string MeshVertexAnimation::makeCookedPath( string_view meshPath, const hashed_string& clipName )
    {
        if ( StringUtil::endsWith( meshPath, MeshAssetFormat::kExtension, TextCase::IgnoreCase ) == false || clipName.empty() )
            return string{};
        string path{ meshPath.substr( 0, meshPath.size() - MeshAssetFormat::kExtension.size() ) };
        path.append( "." );
        path.append( StringUtil::toLower( clipName.c_str() ) );
        path.append( kExtension.data(), kExtension.size() );
        return path;
    }

    SW_ASSET_TYPE( MeshVertexAnimation, MeshVertexAnimation::kAssetType );
} // namespace sw

#include "MeshVertexAnimation.cpp.gen.inl"
