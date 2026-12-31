#include "pch.h"

#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Spatial/PositionWelder.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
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
        return asset;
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
    }

    void MeshCollisionAsset::serializeBody( StateIO& io )
    {
        io.list( _listPoint );
        io.list( _listIndex );
        io.list( _listSection, []( StateIO& entryIO, Section& section )
        {
            entryIO.value( section._name );
            entryIO.value( section._firstIndex );
            entryIO.value( section._indexCount );
        } );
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
