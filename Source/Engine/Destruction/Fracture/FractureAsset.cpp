#include "pch.h"

#include "Engine/Destruction/Fracture/FractureAsset.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 파괴 에셋 바이트의 칸 배치입니다. 쓰기와 읽기가 같은 함수(`serializeHead` · `serializeBody`)를 지난다.
         * @details 개수는 모두 머리에 모아 두고 목록 앞에는 붙이지 않는다(`io.list` 꼴이 아니다). 이미 구운 `.fracture` 의 바이트 배치를 지키려는 것이다.
         */
        struct FractureAssetInternal
        {
            /** @brief 머리 칸의 개수들입니다. 쓸 때는 에셋에서 채우고 읽을 때는 바이트에서 채웁니다. */
            struct Counts
            {
                uint32 _leaf{ 0 };
                uint32 _node{ 0 };
                uint32 _child{ 0 };
                uint32 _link{ 0 };
                uint32 _vertex{ 0 };
                uint32 _hull{ 0 };
            };

            /**
             * @brief 개수를 머리에 따로 둔 목록 @p count 개입니다. 읽을 때는 남은 바이트로 담을 수 없는 개수를 할당 전에 거절합니다.
             *        최소 크기는 기본값 원소를 써 본 바이트다(`StateIO::measureElementBytes`).
             */
            template <typename T, typename TElement>
            static void elements( StateIO& io, vector<T>& inoutList, uint32 count, TElement&& element )
            {
                if ( io.isWriting() )
                {
                    if ( inoutList.size() != count )
                        io.fail(); // 머리 개수와 목록이 어긋나면 읽는 쪽이 칸을 밀려 읽는다
                }
                else
                {
                    const uint32 minBytes = StateIO::measureElementBytes<T>( element );
                    if ( io.check( ReadLimits::canHoldCount( count, minBytes, io.getArchive().getRemainingBytes() ) ) == false )
                        return;
                    inoutList.clear();
                    inoutList.resize( count );
                }
                for ( T& entry : inoutList )
                {
                    if ( io.isOk() == false )
                        return;
                    element( io, entry );
                }
            }

            /** @brief 개수 · 씨앗 · 경계입니다. 읽을 때 @p inoutCounts 를 채웁니다. */
            static void serializeHead( StateIO& io, FractureAsset& inoutAsset, Counts& inoutCounts )
            {
                io.value( inoutCounts._leaf );
                io.value( inoutCounts._node );
                io.value( inoutCounts._child );
                io.value( inoutCounts._link );
                io.value( inoutCounts._vertex );
                io.value( inoutCounts._hull );
                io.value( inoutAsset._seed );
                io.value( inoutAsset._boundsMin );
                io.value( inoutAsset._boundsMax );
            }

            /** @brief 노드 · 자식 번호 · 연결 · 조각 · 정점 · 삼각형 슬롯 · 껍질 점입니다. */
            static void serializeBody( StateIO& io, FractureAsset& inoutAsset, const Counts& counts )
            {
                FractureGraph& graph = inoutAsset._graph;
                if ( io.isReading() )
                    graph._leafCount = counts._leaf;
                elements( io, graph._listNode, counts._node, []( StateIO& entryIO, FractureNode& node )
                {
                    entryIO.value( node._centroid );
                    entryIO.value( node._volume );
                    entryIO.valueAs<uint32>( node._parent );
                    entryIO.value( node._firstChild );
                    entryIO.value( node._childCount );
                    entryIO.value( node._firstLeaf );
                    entryIO.value( node._leafCount );
                    entryIO.valueAs<uint32>( node._depth );
                } );
                elements( io, graph._listChildNode, counts._child, []( StateIO& entryIO, uint32& child )
                { entryIO.value( child ); } );
                elements( io, graph._listLink, counts._link, []( StateIO& entryIO, FractureLink& link )
                {
                    entryIO.value( link._leafA );
                    entryIO.value( link._leafB );
                    entryIO.value( link._area );
                } );
                elements( io, inoutAsset._listPiece, counts._leaf, []( StateIO& entryIO, FracturePiece& piece )
                {
                    entryIO.value( piece._boundsMin );
                    entryIO.value( piece._boundsMax );
                    entryIO.value( piece._firstVertex );
                    entryIO.value( piece._vertexCount );
                    entryIO.value( piece._firstHullPoint );
                    entryIO.value( piece._hullPointCount );
                } );
                // 탄젠트는 싣지 않는다. 조각 메시는 `Mesh::setVertices` 가 위치 · 노멀 · UV 로 구한다(`FractureRenderUnits`).
                elements( io, inoutAsset._listVertex, counts._vertex, []( StateIO& entryIO, MeshVertex& vertex )
                {
                    for ( float32& value : vertex._arrPosition )
                    {
                        entryIO.value( value );
                    }
                    for ( float32& value : vertex._arrNormal )
                    {
                        entryIO.value( value );
                    }
                    for ( float32& value : vertex._arrUV )
                    {
                        entryIO.value( value );
                    }
                    for ( float32& value : vertex._arrColor )
                    {
                        entryIO.value( value );
                    }
                } );
                elements( io, inoutAsset._listTriangleSlot, counts._vertex / 3, []( StateIO& entryIO, uint8& slot )
                { entryIO.value( slot ); } );
                elements( io, inoutAsset._listHullPoint, counts._hull, []( StateIO& entryIO, float3& point )
                { entryIO.value( point ); } );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    vector_reference<const MeshVertex> FractureAsset::getPieceVertices( uint32 piece ) const
    {
        if ( piece >= _listPiece.size() )
            return {};
        return vector_reference<const MeshVertex>{ _listVertex.data() + _listPiece[piece]._firstVertex, _listPiece[piece]._vertexCount };
    }

    vector_reference<const float3> FractureAsset::getPieceHull( uint32 piece ) const
    {
        if ( piece >= _listPiece.size() )
            return {};
        return vector_reference<const float3>{ _listHullPoint.data() + _listPiece[piece]._firstHullPoint, _listPiece[piece]._hullPointCount };
    }

    uint32 FractureAsset::countTriangles( FractureSurfaceSlot slot ) const
    {
        uint32 count = 0;
        for ( const uint8 value : _listTriangleSlot )
        {
            if ( value == static_cast<uint8>( slot ) )
                ++count;
        }
        return count;
    }

    void FractureAsset::validate( ValidationContext& context ) const
    {
        _graph.validate( context );
        if ( context.hasError() )
            return;
        if ( _listPiece.size() != _graph._leafCount )
        {
            context.addError( "FractureAsset.Invalid", "piece count differs from leaf count" );
            return;
        }
        if ( _listVertex.size() % 3 != 0 || _listTriangleSlot.size() * 3 != _listVertex.size() )
        {
            context.addError( "FractureAsset.Invalid", "triangle slots do not match the vertex list" );
            return;
        }
        // 누적은 64 비트이고 조각마다 목록 안인지 본다 — 32 비트 합은 돌아서 42 억 정점짜리 조각이 정점 3 개 목록과 "맞았다".
        uint64 expectedVertex = 0;
        for ( const FracturePiece& piece : _listPiece )
        {
            const bool bInvalidPieceVertexRange = piece._firstVertex != expectedVertex || piece._vertexCount % 3 != 0 || piece._vertexCount == 0 ||
                                                  ByteReader::isRangeInside( piece._firstVertex, piece._vertexCount, _listVertex.size() ) == false;
            if ( bInvalidPieceVertexRange )
            {
                context.addError( "FractureAsset.Invalid", "piece vertex ranges must be contiguous triangle lists" );
                return;
            }
            expectedVertex += piece._vertexCount;
            if ( ByteReader::isRangeInside( piece._firstHullPoint, piece._hullPointCount, _listHullPoint.size() ) == false || piece._hullPointCount < 3 )
            {
                context.addError( "FractureAsset.Invalid", "piece hull out of range or too small" );
                return;
            }
        }
        if ( expectedVertex != _listVertex.size() )
        {
            context.addError( "FractureAsset.Invalid", "vertex list longer than the pieces" );
            return;
        }
        const bool bNonFiniteShape = _boundsMin.isFinite() == false || _boundsMax.isFinite() == false ||
                                     ContainerUtil::containsIf( _listHullPoint, []( const float3& point )
        { return point.isFinite() == false; } ) ||
                                     ContainerUtil::containsIf( _listVertex, []( const MeshVertex& vertex )
        { return vertex.getPosition().isFinite() == false; } );
        if ( bNonFiniteShape )
        {
            context.addError( "FractureAsset.Invalid", "non-finite bounds, vertex or hull point" );
            return;
        }
        for ( const uint8 slot : _listTriangleSlot )
        {
            if ( slot >= static_cast<uint8>( FractureSurfaceSlot::Count ) )
            {
                context.addError( "FractureAsset.Invalid", "unknown surface slot" );
                return;
            }
        }
        return;
    }

    void FractureAsset::clear()
    {
        _graph.clear();
        _listPiece.clear();
        _listVertex.clear();
        _listTriangleSlot.clear();
        _listHullPoint.clear();
        _boundsMin = float3{};
        _boundsMax = float3{};
        _seed      = 0;
    }

    void FractureAsset::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        FractureAssetInternal::Counts counts;
        counts._leaf   = _graph._leafCount;
        counts._node   = static_cast<uint32>( _graph._listNode.size() );
        counts._child  = static_cast<uint32>( _graph._listChildNode.size() );
        counts._link   = static_cast<uint32>( _graph._listLink.size() );
        counts._vertex = static_cast<uint32>( _listVertex.size() );
        counts._hull   = static_cast<uint32>( _listHullPoint.size() );
        Archive archive;
        archive.writeFormatHead( kFormat );
        {
            // 쓰기는 값을 바꾸지 않는다(`StateIO::writeObject` 와 같은 약속). 칸 배치 함수 하나를 쓰기 · 읽기가 함께 지나려고 const 를 벗긴다.
            FractureAsset& asset = const_cast<FractureAsset&>( *this );
            StateIO        io( archive );
            FractureAssetInternal::serializeHead( io, asset, counts );
            FractureAssetInternal::serializeBody( io, asset, counts );
        }
        if ( archive.isOk() == false )
        {
            SW_LOG_ERROR_ID( "FractureAsset.CountMismatch", "파괴 에셋을 쓰지 않는다: 조각 · 삼각형 슬롯 수가 잎 · 정점 수와 맞지 않는다" );
            return;
        }
        outBytes.assign( archive.getData(), archive.getData() + archive.getSize() );
    }

    bool FractureAsset::readFromBytes( const uint8* pData, size_t size )
    {
        return StagedRead::into( *this, [&]( FractureAsset& staged )
        {
            Archive archive( pData, pData != nullptr ? size : 0 );
            if ( archive.readFormatHead( kFormat, "fracture asset" ) == false )
                return false;
            StateIO                       io( archive );
            FractureAssetInternal::Counts counts;
            FractureAssetInternal::serializeHead( io, staged, counts );
            if ( io.isOk() == false )
            {
                SW_LOG_ERROR_ID( "FractureAsset.FractureAssetTruncated", "Fracture asset is truncated or its header holds a non-finite value" );
                return false;
            }
            FractureAssetInternal::serializeBody( io, staged, counts );
            io.end();
            const bool bLengthsFit = io.isOk();

            ValidationContext context;
            if ( bLengthsFit )
                staged.validate( context );
            else
                context.addError( "FractureAsset.Invalid", "length mismatch or a non-finite value" );
            if ( context.hasError() )
            {
                SW_LOG_ERROR_ID( "FractureAsset.FractureAssetMalformed", "Fracture asset is malformed: %#", context.joinMessages() );
                return false;
            }
            return true;
        } );
    }

    bool FractureAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        vector<uint8> bytes;
        makeBytes( bytes );
        if ( bytes.empty() )
            return false; // 쓸 수 없는 에셋이다(`makeBytes` 가 까닭을 남겼다)
        return FileUtil::writeFile( absPath, bytes.data(), bytes.size() ).has_value();
    }

    bool FractureAsset::loadFromAsset( const AssetID& assetID )
    {
        // 못 읽은 것은 부르는 쪽이 제 문맥으로 알린다(nullptr).
        return AssetIO::readWholeBinaryAsset( assetID, nullptr, [this]( const vector<uint8>& bytes )
        { return readFromBytes( bytes.data(), bytes.size() ); } );
    }

    string FractureAsset::makePathForMesh( string_view meshPath )
    {
        string path{ PathText::removeExtension( meshPath ) };
        path += kExtension;
        return path;
    }

    string FractureAsset::makeCompanionPath( string_view assetID )
    {
        return StringUtil::endsWith( assetID, MeshAssetFormat::kExtension, TextCase::IgnoreCase ) ? makePathForMesh( assetID ) : string{};
    }
} // namespace sw

SW_ASSET_COMPANION( MeshFracture, &::sw::FractureAsset::makeCompanionPath );
