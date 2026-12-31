#include "pch.h"

#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Spatial/PositionWelder.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Physics/IPhysicsScene.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 삼각형 @p listIndex 의 삼각 메시를 굽습니다. 못 구우면 빈 바이트이고(`validate` 가 거절한다) 까닭을 남깁니다. */
        vector<uint8> cookMeshOrLog( span<const float3> listPoint, span<const uint32> listIndex, const hashed_string& section )
        {
            expected<vector<uint8>> cooked = PhysicsBackend::cookShape3D( PhysicsShapeType3D::TriangleMesh, listPoint, listIndex );
            if ( cooked.has_value() == false )
            {
                SW_LOG_ERROR_ID( "MeshCollisionAsset.MeshNotCooked", "삼각 메시(구간 '%#')를 굽지 못했다: %#", section.c_str(), cooked.error() );
                return {};
            }
            return std::move( *cooked );
        }
    } // namespace

    /** 이미 만든 바디는 옛 기하를 쥔 채 남고(`JoltPhysicsScene::ShapeTable`), 다음에 만드는 바디가 새 판을 받는다. */
    SW_SHARED_ASSET_CACHE( MeshCollisionAsset, MeshCollisionAsset, MeshCollisionAsset::kAssetType.withLoader( AssetTypeLoader::of<MeshCollisionAsset>( MemoryTag::Physics ) ) );

    MeshCollisionAsset MeshCollisionAsset::makeFromMesh( const MeshAssetData& mesh )
    {
        MeshCollisionAsset asset;
        vector<float3>     listPosition;
        listPosition.reserve( mesh._listVertex.size() );
        for ( const MeshVertex& vertex : mesh._listVertex )
        {
            listPosition.push_back( vertex.getPosition() );
        }
        // UV · 노멀만 다른 렌더 정점도 물리에서는 한 점이다. 점 순서는 처음 본 순서라 같은 메시면 같은 파일이 나온다(`PositionWelder`).
        PositionWelder welder;
        vector<uint32> listRemap;
        welder.weldAll( span<const float3>{ listPosition.data(), listPosition.size() }, listRemap );
        asset._listPoint = welder.getPoints();

        const size_t   triangleCount = mesh._listIndex.size() / 3;
        vector<uint32> listKeptBefore( triangleCount + 1, 0u ); // 원래 삼각형 번호 → 그 앞에서 남은 삼각형 수
        asset._listIndex.reserve( triangleCount * 3 );
        for ( size_t triangle = 0; triangle < triangleCount; ++triangle )
        {
            const uint32* const pIndex   = mesh._listIndex.data() + triangle * 3;
            const bool          bInRange = pIndex[0] < listRemap.size() && pIndex[1] < listRemap.size() && pIndex[2] < listRemap.size();
            if ( bInRange ) // 범위 밖은 메시 형식이 이미 거절한다. 여기서는 읽지 않기만 한다
            {
                const uint32 indexA      = listRemap[pIndex[0]];
                const uint32 indexB      = listRemap[pIndex[1]];
                const uint32 indexC      = listRemap[pIndex[2]];
                const bool   bDegenerate = indexA == indexB || indexB == indexC || indexA == indexC;
                if ( bDegenerate == false )
                    asset._listIndex.insert( asset._listIndex.end(), { indexA, indexB, indexC } );
            }
            listKeptBefore[triangle + 1] = static_cast<uint32>( asset._listIndex.size() / 3 );
        }

        asset._listSection.reserve( mesh._listSection.size() );
        for ( const MeshSection& meshSection : mesh._listSection )
        {
            if ( ByteReader::isRangeInside( meshSection._firstIndex, meshSection._indexCount, mesh._listIndex.size() ) == false )
                continue;
            const uint32 firstKept = listKeptBefore[meshSection._firstIndex / 3];
            const uint32 endKept   = listKeptBefore[( meshSection._firstIndex + meshSection._indexCount ) / 3];
            Section      section;
            section._name       = meshSection._name;
            section._firstIndex = firstKept * 3;
            section._indexCount = ( endKept - firstKept ) * 3;
            asset._listSection.push_back( section );
        }
        asset.cookShapes();
        return asset;
    }

    MeshCollisionAsset MeshCollisionAsset::makeTriangleMesh( vector<float3> listPoint, vector<uint32> listIndex )
    {
        MeshCollisionAsset asset;
        asset._listPoint   = std::move( listPoint );
        asset._listIndex   = std::move( listIndex );
        asset._cookVersion = PhysicsBackend::getShapeCookVersion3D();
        // Jolt 는 배경 스레드에서 바디 · 셰이프를 미리 만드는 것을 지원한다.
        // 출처: https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/README.md ("We prepare a batch of physics bodies on a background thread")
        asset._cookedMesh = cookMeshOrLog( span<const float3>{ asset._listPoint.data(), asset._listPoint.size() }, span<const uint32>{ asset._listIndex.data(), asset._listIndex.size() }, hashed_string{} );
        return asset;
    }

    MeshCollisionAsset MeshCollisionAsset::makeConvexHull( vector<float3> listPoint )
    {
        MeshCollisionAsset asset;
        asset._listPoint             = std::move( listPoint );
        asset._cookVersion           = PhysicsBackend::getShapeCookVersion3D();
        expected<vector<uint8>> hull = PhysicsBackend::cookShape3D( PhysicsShapeType3D::ConvexHull, span<const float3>{ asset._listPoint.data(), asset._listPoint.size() }, {} );
        if ( hull.has_value() )
            asset._cookedHull = std::move( *hull );
        return asset;
    }

    void MeshCollisionAsset::cookShapes()
    {
        _cookVersion = PhysicsBackend::getShapeCookVersion3D();
        if ( _listIndex.empty() )
            return; // `validate` 가 거절한다
        const span<const float3> listPoint{ _listPoint.data(), _listPoint.size() };
        _cookedMesh = cookMeshOrLog( listPoint, span<const uint32>{ _listIndex.data(), _listIndex.size() }, hashed_string{} );
        for ( Section& section : _listSection )
        {
            // 전체와 같은 구간 · 빈 구간은 따로 굽지 않는다(`findCookedMesh`).
            if ( section._indexCount == 0 || section._indexCount == _listIndex.size() )
                continue;
            section._cookedMesh = cookMeshOrLog( listPoint, span<const uint32>{ _listIndex.data() + section._firstIndex, section._indexCount }, section._name );
        }

        // 껍질은 평평하거나 넓은 메시에서 수치 오차로 못 지을 수 있다. 삼각 메시로만 쓰는 에셋(길)까지 막지 않는다.
        expected<vector<uint8>> hull = PhysicsBackend::cookShape3D( PhysicsShapeType3D::ConvexHull, listPoint, {} );
        if ( hull.has_value() )
            _cookedHull = std::move( *hull );
        else
            SW_LOG_WARNING_ID( "MeshCollisionAsset.HullNotCooked", "볼록 껍질을 굽지 못했다(삼각 메시로는 쓴다): %#", hull.error() );
        _cookedHash = computeCookedHash();
    }

    uint64 MeshCollisionAsset::computeCookedHash() const
    {
        Hasher hasher;
        hasher.add( _cookedMesh.data(), _cookedMesh.size() ).add( _cookedHull.data(), _cookedHull.size() );
        for ( const Section& section : _listSection )
        {
            hasher.add( section._cookedMesh.data(), section._cookedMesh.size() );
        }
        return hasher.finish();
    }

    span<const uint32> MeshCollisionAsset::findIndices( const hashed_string& section ) const
    {
        if ( section.empty() )
            return span<const uint32>{ _listIndex.data(), _listIndex.size() };
        for ( const Section& entry : _listSection )
        {
            if ( entry._name == section )
                return span<const uint32>{ _listIndex.data() + entry._firstIndex, entry._indexCount };
        }
        return {};
    }

    span<const uint8> MeshCollisionAsset::findCookedMesh( const hashed_string& section ) const
    {
        const span<const uint8> whole{ _cookedMesh.data(), _cookedMesh.size() };
        if ( section.empty() )
            return whole;
        for ( const Section& entry : _listSection )
        {
            if ( entry._name == section )
                return entry._indexCount == _listIndex.size() ? whole : span<const uint8>{ entry._cookedMesh.data(), entry._cookedMesh.size() };
        }
        return {};
    }

    void MeshCollisionAsset::validate( ValidationContext& context ) const
    {
        if ( _listIndex.empty() || _listIndex.size() % 3 != 0 )
        {
            context.addError( "MeshCollisionAsset.Invalid", "삼각형이 없거나 인덱스 수가 3 의 배수가 아니다" );
            return;
        }
        const size_t pointCount = _listPoint.size();
        if ( ContainerUtil::containsIf( _listIndex, [pointCount]( uint32 index )
        { return index >= pointCount; } ) )
        {
            context.addError( "MeshCollisionAsset.Invalid", "인덱스가 점 목록을 벗어난다" );
            return;
        }
        if ( ContainerUtil::containsIf( _listPoint, []( const float3& point )
        { return point.isFinite() == false; } ) )
        {
            context.addError( "MeshCollisionAsset.Invalid", "유한하지 않은 점이 있다" );
            return;
        }
        for ( const Section& section : _listSection )
        {
            const bool bAligned = section._firstIndex % 3 == 0 && section._indexCount % 3 == 0;
            if ( bAligned == false || ByteReader::isRangeInside( section._firstIndex, section._indexCount, _listIndex.size() ) == false )
            {
                context.addError( "MeshCollisionAsset.Invalid", "구간이 인덱스 목록을 벗어나거나 삼각형 경계에 있지 않다" );
                return;
            }
        }
        if ( _cookVersion != PhysicsBackend::getShapeCookVersion3D() )
        {
            context.addError( "MeshCollisionAsset.Invalid", "셰이프를 구운 물리 라이브러리 판이 지금과 다르다 - 다시 임포트 · 쿠킹한다" );
            return;
        }
        const size_t indexCount      = _listIndex.size();
        const bool   bSectionMissing = ContainerUtil::containsIf( _listSection, [indexCount]( const Section& section )
        { return section._indexCount != 0 && section._indexCount != indexCount && section._cookedMesh.empty(); } );
        if ( _cookedMesh.empty() || bSectionMissing )
        {
            context.addError( "MeshCollisionAsset.Invalid", "구운 삼각 메시가 없다" );
            return;
        }
        if ( _cookedHash != computeCookedHash() )
            context.addError( "MeshCollisionAsset.Invalid", "구운 셰이프 바이트가 깨졌다" );
    }

    void MeshCollisionAsset::serializeBody( StateIO& io )
    {
        io.value( _cookVersion );
        io.list( _listPoint );
        io.list( _listIndex );
        io.list( _listSection, []( StateIO& entryIO, Section& section )
        {
            entryIO.value( section._name );
            entryIO.value( section._firstIndex );
            entryIO.value( section._indexCount );
            entryIO.value( section._cookedMesh );
        } );
        io.value( _cookedMesh );
        io.value( _cookedHull );
        io.value( _cookedHash );
    }

    void MeshCollisionAsset::makeBytes( vector<uint8>& outBytes ) const
    {
        Archive archive;
        archive.writeFormatHeader( kFormat );
        {
            // 쓰기는 값을 바꾸지 않는다(`StateIO::writeObject` 와 같은 약속).
            StateIO io( archive );
            const_cast<MeshCollisionAsset&>( *this ).serializeBody( io );
        }
        outBytes = archive.releaseBytes();
    }

    bool MeshCollisionAsset::readFromBytes( const uint8* pData, size_t size )
    {
        return StagedRead::into( *this, [&]( MeshCollisionAsset& staged )
        {
            Archive archive( pData, pData != nullptr ? size : 0 );
            if ( archive.readFormatHeader( kFormat, "mesh collision asset" ) == false )
                return false;
            StateIO io( archive );
            staged.serializeBody( io );
            io.end();
            ValidationContext context;
            if ( io.isOk() )
                staged.validate( context );
            else
                context.addError( "MeshCollisionAsset.Invalid", "길이가 맞지 않거나 유한하지 않은 값이 있다" );
            if ( context.hasError() )
            {
                SW_LOG_ERROR_ID( "MeshCollisionAsset.Malformed", "메시 충돌 에셋이 깨졌다: %#", context.joinMessages() );
                return false;
            }
            return true;
        } );
    }

    bool MeshCollisionAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        ValidationContext context;
        validate( context );
        if ( context.hasError() )
        {
            SW_LOG_ERROR_ID( "MeshCollisionAsset.NotWritten", "메시 충돌 에셋 '%#' 을 쓰지 않는다: %#", absPath.str(), context.joinMessages() );
            return false;
        }
        vector<uint8> bytes;
        makeBytes( bytes );
        return FileUtil::writeFile( absPath, bytes ).has_value();
    }

    bool MeshCollisionAsset::loadFromAsset( const AssetID& assetID )
    {
        // 못 읽은 것은 부르는 쪽이 제 문맥으로 알린다(nullptr).
        return AssetIO::readWholeBinaryAsset( assetID, nullptr, [this]( const vector<uint8>& bytes )
        { return readFromBytes( bytes.data(), bytes.size() ); } );
    }

    string MeshCollisionAsset::makePathForMesh( string_view meshPath )
    {
        string path{ PathUtil::removeExtension( meshPath ) };
        path += kExtension;
        return path;
    }
} // namespace sw
