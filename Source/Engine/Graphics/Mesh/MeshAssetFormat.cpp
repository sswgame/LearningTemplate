#include "pch.h"

#include "Engine/Graphics/Mesh/MeshAssetFormat.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"

namespace sw
{
    namespace
    {
        /**
         * @struct MeshAssetFormatInternal
         * @brief 리틀 엔디언 바이트 읽기 · 쓰기입니다. 호스트 바이트 순서에 기대지 않도록 값을 바이트로 나눠 씁니다.
         */
        struct MeshAssetFormatInternal
        {
            static constexpr FormatDesc kFormat{ "SWMS", MeshAssetFormat::kVersion };

            /** @brief 파일 머리의 매직(`SWMS`)입니다. */
            /** @brief 정점 플래그의 비트 0 입니다 — 바이탄젠트 부호가 -1 이면 켭니다(탄젠트 w). */
            static constexpr uint32 kFlagBitangentNegative = 1u;
            /** @brief 정점 플래그의 비트 1 입니다 — 이음매 정점이면 켭니다(`MeshVertex::isOnSeam`). */
            static constexpr uint32 kFlagSeam = 2u;
            /** @brief 정점 플래그의 비트 2 부터 변 묶음(`MeshVertex::getSeamEdgeMask`)입니다. */
            static constexpr uint32 kSeamEdgeMaskShift = 2u;
            static constexpr uint32 kSeamEdgeMaskBits  = MeshVertex::kSeamEdgeMaskAll << kSeamEdgeMaskShift;
            /** @brief UV 경계(`_min` · `_max` 의 u · v)입니다 — 머리에 싣고 정점의 `unorm16x2` UV 를 이 사각형 안으로 정규화합니다. */
            struct UVBounds
            {
                float32 _arrMin[2]{};
                float32 _arrMax[2]{};
            };

            /** @brief 정점 목록들의 UV 를 모두 덮는 경계입니다. 목록이 모두 비었으면 0 입니다. */
            static UVBounds computeUVBounds( const vector<MeshVertex>& listFirst, const vector<MeshLODLevel>& listLevel )
            {
                UVBounds   bounds{};
                bool       bAny    = false;
                const auto include = [&]( const vector<MeshVertex>& listVertex )
                {
                    for ( const MeshVertex& vertex : listVertex )
                    {
                        for ( uint32 axis = 0; axis < 2; ++axis )
                        {
                            const float32 value = vertex._arrUV[axis];
                            if ( MathUtil::isFinite( value ) == false )
                                continue;
                            bounds._arrMin[axis] = bAny ? MathUtil::min( bounds._arrMin[axis], value ) : value;
                            bounds._arrMax[axis] = bAny ? MathUtil::max( bounds._arrMax[axis], value ) : value;
                        }
                        bAny = true;
                    }
                };
                include( listFirst );
                for ( const MeshLODLevel& level : listLevel )
                {
                    include( level._listVertex );
                }
                return bounds;
            }

            /** @brief UV 경계를 머리 자리에 씁니다(최소 u · v, 최대 u · v). */
            static void appendUVBounds( vector<uint8>& outBytes, const UVBounds& bounds )
            {
                ByteOrderCodec::appendFloat32( outBytes, bounds._arrMin[0] );
                ByteOrderCodec::appendFloat32( outBytes, bounds._arrMin[1] );
                ByteOrderCodec::appendFloat32( outBytes, bounds._arrMax[0] );
                ByteOrderCodec::appendFloat32( outBytes, bounds._arrMax[1] );
            }

            /** @brief UV 경계를 머리에서 읽습니다. 유한하지 않거나 최대가 최소보다 작으면 false 입니다. */
            [[nodiscard]] static bool readUVBounds( ByteReader& reader, UVBounds& outBounds )
            {
                outBounds._arrMin[0] = reader.readFloat32();
                outBounds._arrMin[1] = reader.readFloat32();
                outBounds._arrMax[0] = reader.readFloat32();
                outBounds._arrMax[1] = reader.readFloat32();
                return reader.hasFailed() == false && outBounds._arrMin[0] <= outBounds._arrMax[0] && outBounds._arrMin[1] <= outBounds._arrMax[1];
            }

            /** @brief UV 한 성분을 경계 안의 [0, 1] 로 옮겨 `unorm16` 으로 담습니다. 경계 폭이 0 이면 0 입니다. */
            static uint16 packUV( float32 value, float32 minValue, float32 maxValue )
            {
                const float32 extent = maxValue - minValue;
                return unorm16::fromFloat( extent > 0.0f ? ( value - minValue ) / extent : 0.0f ).getRaw();
            }

            /** @brief `unorm16` UV 한 성분을 경계 안의 값으로 풉니다. */
            static float32 unpackUV( uint16 raw, float32 minValue, float32 maxValue )
            {
                return minValue + unorm16::fromRaw( raw ).toFloat() * ( maxValue - minValue );
            }

            /** @brief 옥타헤드럴 좌표를 쓰기 위해 `snorm16` 두 개를 리틀 엔디언으로 붙입니다. */
            static void appendOctahedral( vector<uint8>& outBytes, const float3& direction )
            {
                const OctahedralNormal packed = OctahedralNormal::fromNormal( direction );
                ByteOrderCodec::appendUint16( outBytes, static_cast<uint16>( packed._u.getRaw() ) );
                ByteOrderCodec::appendUint16( outBytes, static_cast<uint16>( packed._v.getRaw() ) );
            }

            /** @brief `appendOctahedral` 로 쓴 4 바이트를 단위 벡터로 풉니다. */
            static float3 readOctahedral( ByteReader& reader )
            {
                const int16            u = static_cast<int16>( reader.readUint16() );
                const int16            v = static_cast<int16>( reader.readUint16() );
                const OctahedralNormal packed{ snorm16::fromRaw( u ), snorm16::fromRaw( v ) };
                return packed.toNormal();
            }
            /** @brief 모프 타깃 덩어리의 이름입니다. */
            static constexpr uint8 kArrMorphChunk[4] = { 'M', 'R', 'P', 'H' };
            /** @brief 모프 차이 하나의 바이트 수입니다(정점 번호 uint32 + float32 여섯). */
            static constexpr uint32 kMorphDeltaSize = 4 + 6 * 4;
            /** @brief 구간 덩어리의 이름입니다. */
            static constexpr uint8 kArrSectionChunk[4] = { 'S', 'E', 'C', 'T' };
            /** @brief 구간 날 이름 덩어리의 이름입니다(`SECT` 뒤 — 구간마다 원본 머티리얼 · 메시 이름). */
            static constexpr uint8 kArrSectionSourceChunk[4] = { 'S', 'S', 'R', 'C' };
            /** @brief 낮은 상세 단계 덩어리의 이름입니다. */
            static constexpr uint8 kArrLODChunk[4] = { 'L', 'O', 'D', 'S' };
            /** @brief 스킨드 메시의 낮은 상세 단계 스킨 덩어리의 이름입니다(`LODS` 덩어리 뒤에 온다). */
            static constexpr uint8 kArrLODSkinChunk[4] = { 'L', 'S', 'K', 'N' };
            /** @brief 팔면체 임포스터 덩어리의 이름입니다(LOD 사슬의 마지막 단계 — 아틀라스는 옆 폴더의 DDS). */
            static constexpr uint8 kArrImpostorChunk[4] = { 'I', 'M', 'P', 'O' };
            /** @brief 임포스터 덩어리 내용의 바이트 수입니다(uint32 둘 + float32 넷). */
            static constexpr uint32 kImpostorChunkSize = 4 * 2 + 4 * 4;
            /** @brief float 정점 색 덩어리의 이름입니다(`MeshVertexColorEncoding::Float32`). */
            static constexpr uint8 kArrDataColorChunk[4] = { 'D', 'C', 'O', 'L' };
            /** @brief float 정점 색 하나의 바이트 수입니다(float32 넷). */
            static constexpr uint32 kDataColorSize = 4 * 4;

            /** @brief 기본 정점과 LOD 단계 정점의 수입니다(`DCOL` 덩어리가 싣는 색의 수). */
            static size_t countAllVertices( const vector<MeshVertex>& listVertex, const vector<MeshLODLevel>& listLevel )
            {
                size_t count = listVertex.size();
                for ( const MeshLODLevel& level : listLevel )
                {
                    count += level._listVertex.size();
                }
                return count;
            }

            /** @brief float 정점 색 덩어리(`DCOL`)를 씁니다. 8 비트 색으로 담는 메시는 쓰지 않습니다(그런 메시는 이전 파일과 바이트까지 같다). */
            static void appendDataColorChunk( vector<uint8>& outBytes, const MeshAssetData& data )
            {
                if ( data._colorEncoding != MeshVertexColorEncoding::Float32 )
                    return;
                const size_t lengthOffset = beginChunk( outBytes, kArrDataColorChunk );
                const auto   append       = [&outBytes]( const vector<MeshVertex>& listVertex )
                {
                    for ( const MeshVertex& vertex : listVertex )
                    {
                        for ( const float32 value : vertex._arrColor )
                        {
                            ByteOrderCodec::appendFloat32( outBytes, value );
                        }
                    }
                };
                append( data._listVertex );
                for ( const MeshLODLevel& level : data._listLOD )
                {
                    append( level._listVertex );
                }
                finishChunk( outBytes, lengthOffset );
            }

            /** @brief float 정점 색 덩어리 내용으로 이미 읽은 정점(기본 · LOD)의 색을 바꿉니다. 길이가 정점 수와 맞지 않거나 유한하지 않은 값이 있으면 false 입니다. */
            [[nodiscard]] static bool readDataColorChunk( ByteReader& chunk, uint32 chunkLength, MeshAssetData& ioData )
            {
                if ( static_cast<uint64>( chunkLength ) != static_cast<uint64>( countAllVertices( ioData._listVertex, ioData._listLOD ) ) * kDataColorSize )
                    return false;
                const auto read = [&chunk]( vector<MeshVertex>& listVertex )
                {
                    for ( MeshVertex& vertex : listVertex )
                    {
                        for ( float32& value : vertex._arrColor )
                        {
                            value = chunk.readFloat32();
                        }
                    }
                };
                read( ioData._listVertex );
                for ( MeshLODLevel& level : ioData._listLOD )
                {
                    read( level._listVertex );
                }
                if ( chunk.hasFailed() || chunk.isFullyRead() == false )
                    return false;
                ioData._colorEncoding = MeshVertexColorEncoding::Float32;
                return true;
            }

            /** @brief 임포스터 덩어리(`IMPO`)를 씁니다. 임포스터가 없으면 쓰지 않습니다(없는 메시는 이전 파일과 바이트까지 같다). */
            static void appendImpostorChunk( vector<uint8>& outBytes, const MeshImpostor& impostor )
            {
                if ( impostor._framesPerAxis == 0u )
                    return;
                const size_t lengthOffset = beginChunk( outBytes, kArrImpostorChunk );
                ByteOrderCodec::appendUint32( outBytes, impostor._framesPerAxis );
                ByteOrderCodec::appendUint32( outBytes, impostor._frameResolution );
                ByteOrderCodec::appendFloat32( outBytes, impostor._center._x );
                ByteOrderCodec::appendFloat32( outBytes, impostor._center._y );
                ByteOrderCodec::appendFloat32( outBytes, impostor._center._z );
                ByteOrderCodec::appendFloat32( outBytes, impostor._radius );
                finishChunk( outBytes, lengthOffset );
            }
            /** @brief 임포스터 덩어리 내용을 읽습니다. 길이가 맞지 않거나 칸이 범위 밖이면(`MeshImpostor::isValid`) false 입니다. */
            [[nodiscard]] static bool readImpostorChunk( ByteReader& chunk, MeshImpostor& outImpostor )
            {
                MeshImpostor impostor{};
                impostor._framesPerAxis    = chunk.readUint32();
                impostor._frameResolution  = chunk.readUint32();
                impostor._center._x        = chunk.readFloat32();
                impostor._center._y        = chunk.readFloat32();
                impostor._center._z        = chunk.readFloat32();
                impostor._radius           = chunk.readFloat32();
                const bool bReadWholeChunk = chunk.hasFailed() == false && chunk.isFullyRead();
                if ( bReadWholeChunk == false || impostor.isValid() == false )
                    return false;
                outImpostor = impostor;
                return true;
            }

            /**
             * @brief 정점 배열을 씁니다. 탄젠트는 받은 값이 아니라 기준(`Mesh::computeTangents`)으로 구해 싣는다 — 파일의 탄젠트가 런타임 메시와 늘 같다.
             * @details LOD 단계는 단계마다 따로 부른다 — 탄젠트를 묶는 이웃은 같은 단계의 삼각형뿐이다.
             */
            static void appendVertices( vector<uint8>& outBytes, const vector<MeshVertex>& listSource, const vector<uint32>& listIndex, const UVBounds& uvBounds )
            {
                vector<MeshVertex> listVertex = listSource;
                Mesh::computeTangents( listVertex, listIndex );
                Mesh::refineSeamEdges( listVertex, listIndex );
                // 정점 하나(32 바이트): 위치 float32 3 · 노멀 옥타헤드럴 4 · 탄젠트 옥타헤드럴 4 · UV unorm16x2 4 · 색 unorm8x4 4 · 플래그 uint32 4.
                for ( const MeshVertex& vertex : listVertex )
                {
                    for ( const float32 value : vertex._arrPosition )
                    {
                        ByteOrderCodec::appendFloat32( outBytes, value );
                    }
                    appendOctahedral( outBytes, float3{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2] } );
                    appendOctahedral( outBytes, float3{ vertex._arrTangent[0], vertex._arrTangent[1], vertex._arrTangent[2] } );
                    for ( uint32 axis = 0; axis < 2; ++axis )
                    {
                        ByteOrderCodec::appendUint16( outBytes, packUV( vertex._arrUV[axis], uvBounds._arrMin[axis], uvBounds._arrMax[axis] ) );
                    }
                    for ( const float32 value : vertex._arrColor )
                    {
                        outBytes.push_back( unorm8::fromFloat( value ).getRaw() );
                    }
                    ByteOrderCodec::appendUint32( outBytes, ( vertex._arrTangent[3] < 0.0f ? kFlagBitangentNegative : 0u ) | ( vertex.isOnSeam() ? kFlagSeam : 0u ) | ( vertex.getSeamEdgeMask() << kSeamEdgeMaskShift ) );
                }
            }

            /** @brief 인덱스를 정점 @p vertexCount 개에 맞는 폭(`MeshAssetFormat::getIndexBytes`)으로 씁니다. */
            static void appendIndices( vector<uint8>& outBytes, const vector<uint32>& listIndex, uint32 vertexCount )
            {
                const bool bShort = MeshAssetFormat::getIndexBytes( vertexCount ) == sizeof( uint16 );
                for ( const uint32 index : listIndex )
                {
                    if ( bShort )
                        ByteOrderCodec::appendUint16( outBytes, static_cast<uint16>( index ) );
                    else
                        ByteOrderCodec::appendUint32( outBytes, index );
                }
            }

            /** @brief 인덱스 @p indexCount 개를 정점 @p vertexCount 개의 폭으로 읽습니다. 삼각형이 아니거나 번호가 @p vertexCount 를 넘으면 false 입니다. */
            [[nodiscard]] static bool readIndices( ByteReader& reader, uint32 indexCount, uint32 vertexCount, vector<uint32>& outListIndex )
            {
                if ( indexCount == 0 || indexCount % 3 != 0 )
                    return false;
                const uint32 indexBytes = MeshAssetFormat::getIndexBytes( vertexCount );
                return reader.readList( outListIndex, indexCount, indexBytes, [&]( uint32& index ) -> bool
                {
                    index = indexBytes == sizeof( uint16 ) ? static_cast<uint32>( reader.readUint16() ) : reader.readUint32();
                    return index < vertexCount;
                } );
            }

            /** @brief 낮은 상세 단계 덩어리(`LODS`)를 씁니다. 단계 수, 단계마다 단순화 오차 · 정점 수 · 인덱스 수 · 정점 · 인덱스. 단계가 없으면 쓰지 않습니다. */
            static void appendLODChunk( vector<uint8>& outBytes, const vector<MeshLODLevel>& listLevel, const UVBounds& uvBounds )
            {
                if ( listLevel.empty() )
                    return;
                const size_t lengthOffset = beginChunk( outBytes, kArrLODChunk );
                ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( listLevel.size() ) );
                for ( const MeshLODLevel& level : listLevel )
                {
                    ByteOrderCodec::appendFloat32( outBytes, level._error );
                    ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( level._listVertex.size() ) );
                    ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( level._listIndex.size() ) );
                    appendVertices( outBytes, level._listVertex, level._listIndex, uvBounds );
                    appendIndices( outBytes, level._listIndex, static_cast<uint32>( level._listVertex.size() ) );
                }
                finishChunk( outBytes, lengthOffset );
            }

            /**
             * @brief 낮은 상세 단계 덩어리 내용을 읽습니다. 길이 · 탄젠트가 맞지 않으면 false 입니다.
             * @details 정점 수와 오차의 뜻(삼각형 · 줄지 않는 오차 · 스킨 없는 메시)은 메시가 다시 본다(`Mesh::setLODs`). 규칙은 한 곳에 둔다.
             */
            [[nodiscard]] static bool readLODChunk( ByteReader& chunk, const UVBounds& uvBounds, vector<MeshLODLevel>& outListLevel )
            {
                const bool bRead = chunk.readCountedList( outListLevel, sizeof( uint32 ) * 3, [&]( MeshLODLevel& level ) -> bool
                {
                    level._error             = chunk.readFloat32();
                    const uint32 vertexCount = chunk.readUint32();
                    const uint32 indexCount  = chunk.readUint32();
                    return readVertices( chunk, vertexCount, uvBounds, level._listVertex ) && readIndices( chunk, indexCount, vertexCount, level._listIndex );
                } );
                return bRead && chunk.isFullyRead();
            }

            /** @brief 스킨 정점을 씁니다(뼈 번호 uint16 넷 + 가중치 float32 넷 — `MeshAssetFormat::kSkinVertexSize`). */
            static void appendSkinVertices( vector<uint8>& outBytes, const vector<MeshSkinVertex>& listSkin )
            {
                for ( const MeshSkinVertex& skin : listSkin )
                {
                    for ( const uint16 joint : skin._arrJoint )
                    {
                        ByteOrderCodec::appendUint16( outBytes, joint );
                    }
                    for ( const float32 weight : skin._arrWeight )
                    {
                        ByteOrderCodec::appendFloat32( outBytes, weight );
                    }
                }
            }

            /** @brief 낮은 상세 단계의 스킨 덩어리(`LSKN`)를 씁니다 — 단계 수, 단계마다 정점 수 · 스킨 정점. 스킨 있는 단계가 없으면 쓰지 않습니다(스킨 없는 메시는 이전 파일과 바이트까지 같다). */
            static void appendLODSkinChunk( vector<uint8>& outBytes, const vector<MeshLODLevel>& listLevel )
            {
                bool bAnySkin = false;
                for ( const MeshLODLevel& level : listLevel )
                {
                    bAnySkin = bAnySkin || level._listSkinVertex.empty() == false;
                }
                if ( bAnySkin == false )
                    return;
                const size_t lengthOffset = beginChunk( outBytes, kArrLODSkinChunk );
                ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( listLevel.size() ) );
                for ( const MeshLODLevel& level : listLevel )
                {
                    ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( level._listSkinVertex.size() ) );
                    appendSkinVertices( outBytes, level._listSkinVertex );
                }
                finishChunk( outBytes, lengthOffset );
            }

            /**
             * @brief 낮은 상세 단계의 스킨 덩어리 내용을 읽어 이미 읽은 단계(`LODS`)에 붙입니다. 단계 수 · 정점 수가 맞지 않거나 뼈 번호가 @p skinBoneCount 를 넘으면 false 입니다.
             */
            [[nodiscard]] static bool readLODSkinChunk( ByteReader& chunk, uint32 skinBoneCount, vector<MeshLODLevel>& ioListLevel )
            {
                const uint32 levelCount      = chunk.readUint32();
                const bool   bNoSkinToAttach = skinBoneCount == 0 || levelCount != ioListLevel.size();
                if ( chunk.hasFailed() || bNoSkinToAttach )
                    return false;
                for ( MeshLODLevel& level : ioListLevel )
                {
                    const uint32 vertexCount = chunk.readUint32();
                    if ( chunk.hasFailed() || vertexCount != level._listVertex.size() )
                        return false;
                    if ( readSkinVertices( chunk, vertexCount, skinBoneCount, level._listSkinVertex ) == false )
                        return false;
                }
                return chunk.isFullyRead();
            }

            /** @brief 덩어리 이름 넷과 길이 자리를 쓰고, 길이 자리의 위치를 돌려줍니다(내용을 쓴 뒤 `finishChunk` 가 채운다). */
            static size_t beginChunk( vector<uint8>& outBytes, const uint8 ( &arrName )[4] )
            {
                for ( const uint8 letter : arrName )
                {
                    outBytes.push_back( letter );
                }
                const size_t lengthOffset = outBytes.size();
                ByteOrderCodec::appendUint32( outBytes, 0u );
                return lengthOffset;
            }

            static void finishChunk( vector<uint8>& outBytes, size_t lengthOffset )
            {
                const uint32 contentLength = static_cast<uint32>( outBytes.size() - lengthOffset - 4 );
                for ( uint32 byteIndex = 0; byteIndex < 4; ++byteIndex )
                {
                    outBytes[lengthOffset + byteIndex] = static_cast<uint8>( ( contentLength >> ( byteIndex * 8 ) ) & 0xFFu );
                }
            }

            /** @brief 구간 덩어리(`SECT`)를 씁니다 — 구간 수, 구간마다 이름 길이 · 이름 · 첫 인덱스 · 인덱스 수 · 시점 가시성. 구간이 없으면 쓰지 않습니다. */
            static void appendSectionChunk( vector<uint8>& outBytes, const vector<MeshSection>& listSection )
            {
                if ( listSection.empty() )
                    return;
                const size_t lengthOffset = beginChunk( outBytes, kArrSectionChunk );
                ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( listSection.size() ) );
                for ( const MeshSection& section : listSection )
                {
                    const string_view name = section._name.c_str();
                    ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( name.size() ) );
                    outBytes.insert( outBytes.end(), reinterpret_cast<const uint8*>( name.data() ), reinterpret_cast<const uint8*>( name.data() ) + name.size() );
                    ByteOrderCodec::appendUint32( outBytes, section._firstIndex );
                    ByteOrderCodec::appendUint32( outBytes, section._indexCount );
                    ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( section._personVisibility ) );
                }
                finishChunk( outBytes, lengthOffset );
            }

            static void appendString( vector<uint8>& outBytes, string_view text )
            {
                ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( text.size() ) );
                outBytes.insert( outBytes.end(), reinterpret_cast<const uint8*>( text.data() ), reinterpret_cast<const uint8*>( text.data() ) + text.size() );
            }

            /**
             * @brief 구간 날 이름 덩어리(`SSRC`)를 씁니다 — 구간 수, 구간마다 머티리얼 이름 · 메시 이름. 날 이름이 있는 구간이 없으면 쓰지 않습니다(옛 파일과 같은 바이트).
             * @details 덩어리를 따로 두어 판을 올리지 않는다 — 옛 `.mesh` 는 이 덩어리 없이 그대로 읽힌다.
             */
            static void appendSectionSourceChunk( vector<uint8>& outBytes, const vector<MeshSection>& listSection )
            {
                const bool bAnySource = VectorUtil::containsIf( listSection, []( const MeshSection& section )
                { return section.hasSourceNames(); } );
                if ( bAnySource == false )
                    return;
                const size_t lengthOffset = beginChunk( outBytes, kArrSectionSourceChunk );
                ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( listSection.size() ) );
                for ( const MeshSection& section : listSection )
                {
                    appendString( outBytes, section._sourceMaterial.c_str() );
                    appendString( outBytes, section._sourceNode.c_str() );
                }
                finishChunk( outBytes, lengthOffset );
            }

            /** @brief 구간 날 이름 덩어리를 읽습니다. 구간 덩어리 뒤에 와야 하고 구간 수가 같아야 합니다. */
            [[nodiscard]] static bool readSectionSourceChunk( ByteReader& chunk, vector<MeshSection>& inoutListSection )
            {
                if ( inoutListSection.empty() || chunk.readUint32() != static_cast<uint32>( inoutListSection.size() ) )
                    return false;
                for ( MeshSection& section : inoutListSection )
                {
                    string_view material;
                    string_view node;
                    material = chunk.readStringView();
                    node     = chunk.readStringView();
                    if ( chunk.hasFailed() )
                        return false;
                    section._sourceMaterial = hashed_string( string( material ) );
                    section._sourceNode     = hashed_string( string( node ) );
                }
                return chunk.isFullyRead();
            }

            /** @brief 구간 덩어리 내용을 읽습니다. 길이 · 범위 · 가시성 값이 맞지 않으면 false 입니다(범위와 이름 중복은 `Mesh::setSections` 가 다시 본다). */
            [[nodiscard]] static bool readSectionChunk( ByteReader& chunk, uint32 indexCount, vector<MeshSection>& outListSection )
            {
                const bool bRead = chunk.readCountedList( outListSection, sizeof( uint32 ) * 4, [&]( MeshSection& section ) -> bool
                {
                    string_view name;
                    name = chunk.readStringView();
                    if ( chunk.hasFailed() )
                        return false;
                    section._name              = hashed_string( string( name ) );
                    section._firstIndex        = chunk.readUint32();
                    section._indexCount        = chunk.readUint32();
                    const uint32 visibility    = chunk.readUint32();
                    const bool   bValidSection = visibility < static_cast<uint32>( MeshPersonVisibility::Count ) && ByteReader::isRangeInside( section._firstIndex, section._indexCount, indexCount );
                    if ( bValidSection == false )
                        return false;
                    section._personVisibility = static_cast<MeshPersonVisibility>( visibility );
                    return true;
                } );
                return bRead && chunk.isFullyRead();
            }

            // 파일의 정점은 압축 배치이고 메모리의 `MeshVertex`(float32 16 개)와 크기가 다르다 — 배치를 바꾸면 `kFormat` 의 판을 올리고 모델을 다시 임포트한다.
            static_assert( MeshAssetFormat::kVertexSize == 3 * sizeof( float32 ) + 2 * sizeof( OctahedralNormal ) + sizeof( unorm16x2 ) + sizeof( unorm8x4 ) + sizeof( uint32 ),
                           "kVertexSize must match the packed layout (position, normal, tangent, uv, color, flags)" );
            static_assert( MeshAssetFormat::kHeaderSize == 28 + sizeof( UVBounds ), "kHeaderSize must hold the fixed fields and the UV bounds" );
            static_assert( MeshAssetFormat::kSkinVertexSize == 4 * sizeof( uint16 ) + 4 * sizeof( float32 ), "kSkinVertexSize must match the skin layout" );

            /** @brief 원점에서 가장 먼 정점까지의 거리입니다(`Mesh::getBoundingRadius` 와 같은 정의). */
            static float32 computeBoundingRadius( const vector<MeshVertex>& listVertex )
            {
                float32 maxLengthSquared = 0.0f;
                for ( const MeshVertex& vertex : listVertex )
                {
                    const float32 lengthSquared = vertex._arrPosition[0] * vertex._arrPosition[0] + vertex._arrPosition[1] * vertex._arrPosition[1] +
                                                  vertex._arrPosition[2] * vertex._arrPosition[2];
                    maxLengthSquared = MathUtil::max( maxLengthSquared, lengthSquared );
                }
                return MathUtil::sqrt( maxLengthSquared );
            }

            /**
             * @brief 정점 @p vertexCount 개를 읽어 풉니다. 잘렸거나 유한하지 않은 위치가 있거나 플래그에 모르는 비트가 있으면 false 입니다.
             * @details 법선 · 탄젠트는 옥타헤드럴을 풀어 단위 길이이고 탄젠트 w 는 플래그에서 ±1 로 복원한다.
             */
            [[nodiscard]] static bool readVertices( ByteReader& reader, uint32 vertexCount, const UVBounds& uvBounds, vector<MeshVertex>& outListVertex )
            {
                return reader.readList( outListVertex, vertexCount, MeshAssetFormat::kVertexSize, [&]( MeshVertex& vertex ) -> bool
                {
                    for ( float32& value : vertex._arrPosition )
                    {
                        value = reader.readFloat32();
                    }
                    const float3 normal  = readOctahedral( reader );
                    const float3 tangent = readOctahedral( reader );
                    vertex._arrNormal[0] = normal._x;
                    vertex._arrNormal[1] = normal._y;
                    vertex._arrNormal[2] = normal._z;
                    for ( uint32 axis = 0; axis < 2; ++axis )
                    {
                        vertex._arrUV[axis] = unpackUV( reader.readUint16(), uvBounds._arrMin[axis], uvBounds._arrMax[axis] );
                    }
                    for ( float32& value : vertex._arrColor )
                    {
                        value = unorm8::fromRaw( reader.readUint8() ).toFloat();
                    }
                    const uint32 flags = reader.readUint32();
                    const bool   bSeam = ( flags & kFlagSeam ) != 0u;
                    // 모르는 비트 · 이음매가 아닌데 변 묶음이 있는 정점은 이 형식이 쓰지 않는다.
                    const bool bUnknownBits         = ( flags & ~( kFlagBitangentNegative | kFlagSeam | kSeamEdgeMaskBits ) ) != 0u;
                    const bool bEdgeMaskWithoutSeam = bSeam == false && ( flags & kSeamEdgeMaskBits ) != 0u;
                    if ( bUnknownBits || bEdgeMaskWithoutSeam )
                    {
                        SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetUnknownVertex", "Mesh asset has unknown vertex flags %# - re-import the model", flags );
                        return false;
                    }
                    vertex._arrTangent[0]    = tangent._x;
                    vertex._arrTangent[1]    = tangent._y;
                    vertex._arrTangent[2]    = tangent._z;
                    const float32 handedness = ( flags & kFlagBitangentNegative ) != 0u ? -1.0f : 1.0f;
                    vertex._arrTangent[3]    = bSeam ? MeshVertex::makeSeamTangentW( handedness, ( flags & kSeamEdgeMaskBits ) >> kSeamEdgeMaskShift ) : handedness;
                    return true;
                } );
            }

            /** @brief 본 배치 지문과 역 바인드를 씁니다. */
            static void appendSkinBinding( vector<uint8>& outBytes, const MeshSkinBinding& skinBinding )
            {
                ByteOrderCodec::appendUint64( outBytes, skinBinding._layoutHash );
                for ( const float4x4& inverseBind : skinBinding._listInverseBind )
                {
                    for ( uint32 element = 0; element < 16; ++element )
                    {
                        ByteOrderCodec::appendFloat32( outBytes, ( &inverseBind._11 )[element] );
                    }
                }
            }

            /** @brief 본 배치 지문과 역 바인드 @p boneCount 개를 읽습니다. */
            [[nodiscard]] static bool readSkinBinding( ByteReader& reader, uint32 boneCount, MeshSkinBinding& outSkinBinding )
            {
                outSkinBinding._layoutHash = reader.readUint64();
                return reader.readList( outSkinBinding._listInverseBind, boneCount, MeshAssetFormat::kInverseBindSize, [&]( float4x4& inverseBind ) -> bool
                {
                    for ( uint32 element = 0; element < 16; ++element )
                    {
                        ( &inverseBind._11 )[element] = reader.readFloat32(); // 유한하지 않은 값은 읽기가 넘침으로 거절한다(`ByteReader::readFloat32`)
                    }
                    return true;
                } );
            }

            /** @brief 스킨 정점 @p vertexCount 개를 읽습니다. 뼈 번호가 뼈 수를 넘으면 false 입니다. */
            [[nodiscard]] static bool readSkinVertices( ByteReader& reader, uint32 vertexCount, uint32 skinBoneCount, vector<MeshSkinVertex>& outListSkin )
            {
                return reader.readList( outListSkin, vertexCount, MeshAssetFormat::kSkinVertexSize, [&]( MeshSkinVertex& skin ) -> bool
                {
                    for ( uint16& joint : skin._arrJoint )
                    {
                        joint = reader.readUint16();
                        if ( joint >= skinBoneCount )
                        {
                            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetSkinNames", "Mesh asset skin names bone %# but the skeleton has %# bones", joint, skinBoneCount );
                            return false;
                        }
                    }
                    for ( float32& weight : skin._arrWeight )
                    {
                        weight = reader.readFloat32();
                    }
                    return true;
                } );
            }

            /** @brief 모프 타깃 덩어리 본문을 읽습니다. 길이 · 정점 번호가 맞지 않거나 본문을 다 쓰지 않으면 false 입니다. */
            [[nodiscard]] static bool readMorphChunk( ByteReader& chunk, uint32 vertexCount, vector<MeshMorphTarget>& outListTarget )
            {
                const bool bRead = chunk.readCountedList( outListTarget, sizeof( uint32 ) * 2, [&]( MeshMorphTarget& target ) -> bool
                {
                    string_view name;
                    name = chunk.readStringView();
                    if ( chunk.hasFailed() )
                        return false;
                    target._name = hashed_string( string( name ) );
                    return chunk.readCountedList( target._listDelta, kMorphDeltaSize, [&]( MeshMorphDelta& delta ) -> bool
                    {
                        delta._vertexIndex = chunk.readUint32();
                        delta._position._x = chunk.readFloat32();
                        delta._position._y = chunk.readFloat32();
                        delta._position._z = chunk.readFloat32();
                        delta._normal._x   = chunk.readFloat32();
                        delta._normal._y   = chunk.readFloat32();
                        delta._normal._z   = chunk.readFloat32();
                        return delta._vertexIndex < vertexCount;
                    } );
                } );
                return bRead && chunk.isFullyRead();
            }

            /** @brief 정점 · 스킨 뒤의 선택 덩어리를 모두 읽습니다. 모르는 이름 · 길이가 맞지 않는 덩어리 · 같은 덩어리가 두 번 오면 깨진 파일로 보고 false 입니다. */
            [[nodiscard]] static bool readOptionalChunks( ByteReader& reader, uint32 vertexCount, uint32 indexCount, const UVBounds& uvBounds, MeshAssetData& ioData )
            {
                while ( reader.getRemainingByteCount() > 0 )
                {
                    const uint8* pChunkName = nullptr;
                    pChunkName              = reader.readView( sizeof( kArrMorphChunk ) );
                    if ( reader.hasFailed() || reader.getRemainingByteCount() < sizeof( uint32 ) )
                    {
                        SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetTruncatedChunk", "Mesh asset has a truncated chunk header" );
                        return false;
                    }
                    const bool   bMorph      = Memory::compare( pChunkName, kArrMorphChunk, 4 ) == 0;
                    const bool   bSection    = Memory::compare( pChunkName, kArrSectionChunk, 4 ) == 0;
                    const bool   bSource     = Memory::compare( pChunkName, kArrSectionSourceChunk, 4 ) == 0;
                    const bool   bLOD        = Memory::compare( pChunkName, kArrLODChunk, 4 ) == 0;
                    const bool   bLODSkin    = Memory::compare( pChunkName, kArrLODSkinChunk, 4 ) == 0;
                    const bool   bImpostor   = Memory::compare( pChunkName, kArrImpostorChunk, 4 ) == 0;
                    const bool   bDataColor  = Memory::compare( pChunkName, kArrDataColorChunk, 4 ) == 0;
                    const uint32 chunkLength = reader.readUint32();
                    const bool   bKnownChunk = bMorph || bSection || bSource || bLOD || bLODSkin || bImpostor || bDataColor;
                    const uint8* pChunk      = bKnownChunk ? reader.readView( chunkLength ) : nullptr;
                    if ( bKnownChunk == false || reader.hasFailed() )
                    {
                        SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetUnknownTruncated", "Mesh asset has an unknown or truncated chunk" );
                        return false;
                    }
                    ByteReader chunk{ pChunk, chunkLength };
                    if ( bImpostor )
                    {
                        const bool bFirstFullChunk = ioData._impostor._framesPerAxis == 0u && chunkLength == kImpostorChunkSize;
                        if ( bFirstFullChunk == false || readImpostorChunk( chunk, ioData._impostor ) == false )
                        {
                            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetMalformedImpostor", "Mesh asset has a malformed impostor chunk" );
                            return false;
                        }
                        continue;
                    }
                    if ( bDataColor )
                    {
                        if ( ioData._colorEncoding == MeshVertexColorEncoding::Float32 || readDataColorChunk( chunk, chunkLength, ioData ) == false )
                        {
                            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetMalformedDataColor", "Mesh asset has a malformed float vertex color chunk (it must follow the LOD chunk and hold every vertex)" );
                            return false;
                        }
                        continue;
                    }
                    if ( bLOD )
                    {
                        // float 색 덩어리는 LOD 정점까지 덮으므로 LOD 덩어리가 먼저 온다.
                        const bool bOutOfOrder = ioData._listLOD.empty() == false || ioData._colorEncoding == MeshVertexColorEncoding::Float32;
                        if ( bOutOfOrder || readLODChunk( chunk, uvBounds, ioData._listLOD ) == false )
                        {
                            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetMalformedLOD", "Mesh asset has a malformed LOD chunk" );
                            return false;
                        }
                        continue;
                    }
                    if ( bLODSkin )
                    {
                        if ( readLODSkinChunk( chunk, ioData._skinBinding.getBoneCount(), ioData._listLOD ) == false )
                        {
                            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetMalformedLOD2", "Mesh asset has a malformed LOD skin chunk (it must follow the LOD chunk and match its levels)" );
                            return false;
                        }
                        continue;
                    }
                    if ( bSource )
                    {
                        if ( readSectionSourceChunk( chunk, ioData._listSection ) == false )
                        {
                            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetMalformedSectionSource", "Mesh asset has a malformed section source chunk (it must follow the section chunk and match its count)" );
                            return false;
                        }
                        continue;
                    }
                    if ( bSection )
                    {
                        if ( ioData._listSection.empty() == false || readSectionChunk( chunk, indexCount, ioData._listSection ) == false )
                        {
                            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetMalformedSection", "Mesh asset has a malformed section chunk" );
                            return false;
                        }
                        continue;
                    }
                    if ( ioData._listMorphTarget.empty() == false || readMorphChunk( chunk, vertexCount, ioData._listMorphTarget ) == false )
                    {
                        SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetMalformedMorph", "Mesh asset has a malformed morph target chunk" );
                        return false;
                    }
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool MeshAssetFormat::isMeshAssetPath( string_view path )
    {
        return PathText::hasExtension( path, kExtension );
    }

    void MeshAssetFormat::makeBytes( const MeshAssetData& data, vector<uint8>& outBytes )
    {
        const bool   bSkin         = data.hasSkin();
        const uint32 skinBoneCount = bSkin ? data._skinBinding.getBoneCount() : 0u;
        const size_t skinByteCount = bSkin ? data._listSkinVertex.size() * kSkinVertexSize + sizeof( uint64 ) + static_cast<size_t>( skinBoneCount ) * kInverseBindSize : 0u;
        outBytes.clear();
        outBytes.reserve( kHeaderSize + data._listVertex.size() * kVertexSize + skinByteCount + data._listIndex.size() * getIndexBytes( static_cast<uint32>( data._listVertex.size() ) ) );
        MeshAssetFormatInternal::kFormat.write( outBytes );
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( data._listVertex.size() ) );
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( data._listIndex.size() ) );
        ByteOrderCodec::appendUint32( outBytes, kVertexSize );
        ByteOrderCodec::appendFloat32( outBytes, MeshAssetFormatInternal::computeBoundingRadius( data._listVertex ) );
        ByteOrderCodec::appendUint32( outBytes, skinBoneCount );
        // UV 경계는 기본 정점과 모든 LOD 를 덮는다(LOD 의 UV 가 같은 사각형으로 정규화된다).
        const MeshAssetFormatInternal::UVBounds uvBounds = MeshAssetFormatInternal::computeUVBounds( data._listVertex, data._listLOD );
        MeshAssetFormatInternal::appendUVBounds( outBytes, uvBounds );

        MeshAssetFormatInternal::appendVertices( outBytes, data._listVertex, data._listIndex, uvBounds );
        if ( bSkin )
        {
            for ( const MeshSkinVertex& skin : data._listSkinVertex )
            {
                for ( const uint16 joint : skin._arrJoint )
                {
                    ByteOrderCodec::appendUint16( outBytes, joint );
                }
                for ( const float32 weight : skin._arrWeight )
                {
                    ByteOrderCodec::appendFloat32( outBytes, weight );
                }
            }
            MeshAssetFormatInternal::appendSkinBinding( outBytes, data._skinBinding );
        }
        MeshAssetFormatInternal::appendIndices( outBytes, data._listIndex, static_cast<uint32>( data._listVertex.size() ) );
        // 선택 덩어리 — 모프 타깃(있을 때). 길이는 내용을 다 쓴 뒤 채운다.
        if ( data._listMorphTarget.empty() == false )
        {
            for ( const uint8 letter : MeshAssetFormatInternal::kArrMorphChunk )
            {
                outBytes.push_back( letter );
            }
            const size_t lengthOffset = outBytes.size();
            ByteOrderCodec::appendUint32( outBytes, 0u );
            const size_t contentStart = outBytes.size();
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( data._listMorphTarget.size() ) );
            for ( const MeshMorphTarget& target : data._listMorphTarget )
            {
                const string_view name = target._name.c_str();
                ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( name.size() ) );
                outBytes.insert( outBytes.end(), reinterpret_cast<const uint8*>( name.data() ), reinterpret_cast<const uint8*>( name.data() ) + name.size() );
                ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( target._listDelta.size() ) );
                for ( const MeshMorphDelta& delta : target._listDelta )
                {
                    ByteOrderCodec::appendUint32( outBytes, delta._vertexIndex );
                    const float32 arrValue[6] = { delta._position._x, delta._position._y, delta._position._z, delta._normal._x, delta._normal._y, delta._normal._z };
                    for ( const float32 value : arrValue )
                    {
                        ByteOrderCodec::appendFloat32( outBytes, value );
                    }
                }
            }
            const uint32 contentLength = static_cast<uint32>( outBytes.size() - contentStart );
            for ( uint32 byteIndex = 0; byteIndex < 4; ++byteIndex )
            {
                outBytes[lengthOffset + byteIndex] = static_cast<uint8>( ( contentLength >> ( byteIndex * 8 ) ) & 0xFFu );
            }
        }
        // 선택 덩어리 — 구간(있을 때), 낮은 상세 단계(있을 때).
        MeshAssetFormatInternal::appendSectionChunk( outBytes, data._listSection );
        MeshAssetFormatInternal::appendSectionSourceChunk( outBytes, data._listSection );
        MeshAssetFormatInternal::appendLODChunk( outBytes, data._listLOD, uvBounds );
        MeshAssetFormatInternal::appendLODSkinChunk( outBytes, data._listLOD );
        MeshAssetFormatInternal::appendImpostorChunk( outBytes, data._impostor );
        MeshAssetFormatInternal::appendDataColorChunk( outBytes, data );
    }

    bool MeshAssetFormat::readFromBytes( const uint8* pData, size_t size, MeshAssetData& outData, float32* pOutBoundingRadius )
    {
        using Internal = MeshAssetFormatInternal;
        outData        = MeshAssetData{};
        if ( pData == nullptr || size < kHeaderSize )
        {
            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetShorterHeader", "Mesh asset is shorter than its header (%# bytes)", size );
            return false;
        }
        ByteReader reader{ pData, size };
        if ( MeshAssetFormatInternal::kFormat.read( reader, "mesh asset" ) == false )
            return false;
        const uint32  vertexCount    = reader.readUint32();
        const uint32  indexCount     = reader.readUint32();
        const uint32  vertexSize     = reader.readUint32();
        const float32 boundingRadius = reader.readFloat32();
        const uint32  skinBoneCount  = reader.readUint32();
        if ( vertexSize != kVertexSize )
        {
            SW_LOG_ERROR_ID( "MeshAssetFormat.MeshAssetVersionVertex", "Mesh asset vertex size %# is not the current %# - re-import the model", vertexSize, kVertexSize );
            return false;
        }

        const bool bWholeTriangles = vertexCount > 0 && indexCount > 0 && indexCount % 3 == 0;
        // 정점 수 × 크기를 64 비트로 셈한다 — 깨진 머리의 큰 정점 수가 32 비트로 넘쳐 작은 파일과 "맞아" 보이지 않게 한다.
        const uint64 skinSize     = skinBoneCount > 0 ? static_cast<uint64>( vertexCount ) * kSkinVertexSize + sizeof( uint64 ) + static_cast<uint64>( skinBoneCount ) * kInverseBindSize : 0u;
        const uint64 indexSize    = static_cast<uint64>( indexCount ) * getIndexBytes( vertexCount );
        const uint64 expectedSize = static_cast<uint64>( kHeaderSize ) + static_cast<uint64>( vertexCount ) * kVertexSize + skinSize + indexSize;
        // 정점 · 스킨 · 인덱스 뒤의 남은 바이트는 선택 덩어리다(아래에서 하나씩 읽는다). 모자라면 깨진 파일이다.
        if ( bWholeTriangles == false || expectedSize > static_cast<uint64>( size ) )
        {
            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetDeclaresVertices", "Mesh asset declares %# vertices and %# indices but holds %# bytes (expected %#)", vertexCount, indexCount, size,
                               expectedSize );
            return false;
        }
        // 머리 길이는 위에서 봤다 — 여기까지의 실패는 유한하지 않은 경계 반지름이다.
        if ( reader.hasFailed() || boundingRadius < 0.0f )
        {
            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetInvalidBounding", "Mesh asset has an invalid bounding radius" );
            return false;
        }

        Internal::UVBounds uvBounds{};
        if ( Internal::readUVBounds( reader, uvBounds ) == false )
        {
            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetInvalidUV", "Mesh asset has invalid UV bounds" );
            return false;
        }

        // 본문이 하나라도 깨졌으면 반쯤 읽은 데이터를 남기지 않는다.
        bool bRead = Internal::readVertices( reader, vertexCount, uvBounds, outData._listVertex );
        if ( bRead && skinBoneCount > 0 )
            bRead = Internal::readSkinVertices( reader, vertexCount, skinBoneCount, outData._listSkinVertex ) && Internal::readSkinBinding( reader, skinBoneCount, outData._skinBinding );
        if ( bRead && Internal::readIndices( reader, indexCount, vertexCount, outData._listIndex ) == false )
        {
            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetIndexOutOfRange", "Mesh asset has an index past its %# vertices - re-import the model", vertexCount );
            bRead = false;
        }
        // 길이는 머리에서 맞췄다 — 여기까지의 넘침은 정점 · 스킨의 유한하지 않은 값이다(모르는 플래그 · 뼈 번호는 넘침이 아니고 위에서 이미 알렸다).
        if ( reader.hasFailed() )
            SW_LOG_WARNING_ID( "MeshAssetFormat.MeshAssetNonFinite", "Mesh asset holds a non-finite value - re-import the model" );
        bRead = bRead && Internal::readOptionalChunks( reader, vertexCount, indexCount, uvBounds, outData );
        if ( bRead == false )
        {
            outData = MeshAssetData{};
            return false;
        }
        if ( pOutBoundingRadius != nullptr )
            *pOutBoundingRadius = boundingRadius;
        return true;
    }

    bool MeshAssetFormat::saveToFile( const AbsolutePath& absPath, const MeshAssetData& data )
    {
        vector<uint8> bytes;
        makeBytes( data, bytes );
        return FileUtil::writeFile( absPath, bytes.data(), bytes.size() ).has_value();
    }

    bool MeshAssetFormat::loadFromAsset( const AssetID& assetID, MeshAssetData& outData )
    {
        outData = MeshAssetData{};
        vector<uint8> bytes;
        if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false )
            return false;
        return readFromBytes( bytes.data(), bytes.size(), outData );
    }

} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( MeshAssetFormat, MeshAssetFormat::kAssetType );
} // namespace sw
