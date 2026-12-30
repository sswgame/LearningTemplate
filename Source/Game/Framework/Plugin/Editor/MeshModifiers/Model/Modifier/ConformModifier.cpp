/**
 * @file ConformModifier.cpp
 * @brief 정점을 대상 메시 표면으로 투영해 붙이는 모디파이어입니다. 대상 하나(Conform, 참조 "Target")와 여러 개(Conform Multi, 참조 목록 "Targets")는
 *        대상 칸만 다른 같은 형식이라 등록 id 만 나눈다(FFD 프리셋과 같은 방식).
 * @details 방식: 0 = 가장 가까운 표면 점, 1 = 주축 음의 방향 반직선, 2 = 정점 법선 음의 방향 반직선. 찾은 점에서 표면 법선(원래 점 쪽)으로
 *          오프셋만큼 띄우고, 최대 거리보다 멀면 그 정점은 그대로 둔다. 세기 × 선택 가중치로 섞는다. 대상이 여럿이면 모든 대상의 삼각형을 한 표면으로
 *          묶어 정점마다 가장 가까운(또는 반직선이 먼저 닿는) 표면을 고른다. 빈 이름 · 못 찾은 대상은 건너뛰고, 대상이 모두 없으면 항등이다.
 *          정점 전체를 한 번에 보려고 `applyToMesh` 를 재정의하고, 법선은 면 법선으로 다시 만든다.
 */
#include "pch.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Fit/SurfaceBVH.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 종류 번호 SW_MODIFIER_CONFORM(등록 인자)

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @brief 삼각형 목록을 GPU 프로그램에 싣는 평탄한 BVH(노드 표 + 삼각형 표)로 만들고, 같은 목록이면 지난번 결과를 그대로 씁니다. CPU 질의는 엔진 `SurfaceBVH` 가 맡습니다.
     * @details 노드 = float4 둘: [0] xyz 상자 최소 · w = 안쪽이면 첫 자식 번호(둘째 자식은 +1), 잎이면 첫 삼각형 번호, [1] xyz 상자 최대 · w = 잎의 삼각형 수(0 이면 안쪽).
     *          번호는 float 로 정확한 정수(2^24 미만)다. 삼각형은 잎 순서로 다시 정렬해 float4 셋씩(a · b · c) 싣는다. 중앙값 분할이라 깊이가 log2(삼각형 수 / 잎 크기)이고
     *          셰이더 스택(32)에 넉넉히 들어간다. 상자는 `SurfaceBVH` 와 같이 평평한 삼각형이 부피를 갖게 조금 키운다.
     *          별도 GPU 버퍼가 아니라 프로그램 목록(`g_DeformPrograms`, 구조 버퍼) 안의 구간이다 - 모디파이어마다 새 바인딩을 만들지 않으려는 같은 이유다.
     *          `assign` 은 지난번 목록과 한 바이트도 다르지 않을 때만 다시 만들지 않는다(해시가 아니라 값 비교) - 미리보기가 시간마다 프로그램을 다시 만들어도 BVH 는 한 번만 짓는다.
     */
    class ConformGPUTable
    {
    public:
        static constexpr uint32 kLeafSize = 4;

        ConformGPUTable()
            : _bBuilt{ SW_FALSE }
        {
        }
        /** @brief 목록을 넘깁니다. 지난번과 같으면 그대로 둡니다. */
        void assign( const vector<float3>& listTriangle )
        {
            const size_t byteCount = listTriangle.size() * sizeof( float3 );
            const bool   bSameSize = _bBuilt && listTriangle.size() == _listSource.size();
            if ( bSameSize && Memory::compare( listTriangle.data(), _listSource.data(), byteCount ) == 0 )
                return;
            _listSource = listTriangle;
            _bBuilt     = SW_TRUE;
            rebuild();
        }

        uint32 getTriangleCount() const { return _triangleCount; }
        uint32 getNodeCount() const { return _nodeCount; }
        /** @brief 노드 표(노드마다 float4 둘) 뒤에 삼각형 표(삼각형마다 float4 셋)를 이은 목록입니다. */
        const vector<float4>& getPacked() const { return _listPacked; }

    private:
        static constexpr float32 kCornerWeight = 1.0f / 3.0f; ///< 무게중심에서 꼭짓점 하나의 몫

        struct Node
        {
            float3 _min{ 0.0f, 0.0f, 0.0f };
            float3 _max{ 0.0f, 0.0f, 0.0f };
            uint32 _first{ 0 }; ///< 안쪽이면 첫 자식 번호, 잎이면 첫 삼각형 번호
            uint32 _count{ 0 }; ///< 잎의 삼각형 수(0 이면 안쪽)
        };

        void rebuild()
        {
            _triangleCount = static_cast<uint32>( _listSource.size() / 3 );
            _listPacked.clear();
            _nodeCount = 0;
            if ( _triangleCount == 0 )
                return;
            const float3   padding( MathUtil::kLooseEpsilon );
            vector<float3> listCentroid( _triangleCount );
            vector<uint32> listOrder( _triangleCount );
            for ( uint32 index = 0; index < _triangleCount; ++index )
            {
                const size_t first  = static_cast<size_t>( index ) * 3;
                listOrder[index]    = index;
                listCentroid[index] = ( _listSource[first] + _listSource[first + 1] + _listSource[first + 2] ) * kCornerWeight;
            }
            vector<Node> listNode;
            listNode.reserve( static_cast<size_t>( _triangleCount ) / 2 + 2 );
            listNode.emplace_back();
            buildNode( listNode, 0, 0, _triangleCount, listOrder, listCentroid, padding );
            _nodeCount = static_cast<uint32>( listNode.size() );
            _listPacked.reserve( static_cast<size_t>( _nodeCount ) * 2 + static_cast<size_t>( _triangleCount ) * 3 );
            for ( const Node& node : listNode )
            {
                _listPacked.push_back( float4{ node._min._x, node._min._y, node._min._z, static_cast<float32>( node._first ) } );
                _listPacked.push_back( float4{ node._max._x, node._max._y, node._max._z, static_cast<float32>( node._count ) } );
            }
            for ( const uint32 triangle : listOrder )
            {
                for ( uint32 corner = 0; corner < 3; ++corner )
                {
                    const float3& position = _listSource[triangle * 3 + corner];
                    _listPacked.push_back( float4{ position._x, position._y, position._z, 0.0f } );
                }
            }
        }

        /** @brief 순서 표의 [first, first + count) 를 노드 @p nodeIndex 로 만듭니다(재귀 깊이 = 트리 깊이). */
        void buildNode( vector<Node>& inoutListNode, uint32 nodeIndex, uint32 first, uint32 count, vector<uint32>& inoutListOrder, const vector<float3>& listCentroid,
                        const float3& padding )
        {
            float3 boundsMin   = _listSource[static_cast<size_t>( inoutListOrder[first] ) * 3];
            float3 boundsMax   = boundsMin;
            float3 centroidMin = listCentroid[inoutListOrder[first]];
            float3 centroidMax = centroidMin;
            for ( uint32 index = first; index < first + count; ++index )
            {
                const uint32 triangle = inoutListOrder[index];
                for ( uint32 corner = 0; corner < 3; ++corner )
                {
                    boundsMin = float3::min( boundsMin, _listSource[triangle * 3 + corner] );
                    boundsMax = float3::max( boundsMax, _listSource[triangle * 3 + corner] );
                }
                centroidMin = float3::min( centroidMin, listCentroid[triangle] );
                centroidMax = float3::max( centroidMax, listCentroid[triangle] );
            }
            Node& node = inoutListNode[nodeIndex];
            node._min  = boundsMin - padding;
            node._max  = boundsMax + padding;
            if ( count <= kLeafSize )
            {
                node._first = first;
                node._count = count;
                return;
            }
            // 무게중심 상자의 가장 긴 축에서 중앙값으로 가른다
            const float3 extent = centroidMax - centroidMin;
            uint32       axis   = 0;
            if ( extent._y > extent._x && extent._y >= extent._z )
                axis = 1;
            else if ( extent._z > extent._x && extent._z > extent._y )
                axis = 2;
            const uint32 middle = first + count / 2;
            std::nth_element( inoutListOrder.begin() + first, inoutListOrder.begin() + middle, inoutListOrder.begin() + first + count,
                              [&listCentroid, axis]( uint32 left, uint32 right )
            {
                const float3& a = listCentroid[left];
                const float3& b = listCentroid[right];
                return ( axis == 0 ? a._x < b._x : ( axis == 1 ? a._y < b._y : a._z < b._z ) );
            } );
            const uint32 childBase = static_cast<uint32>( inoutListNode.size() );
            inoutListNode.emplace_back();
            inoutListNode.emplace_back();
            inoutListNode[nodeIndex]._first = childBase; // 재할당으로 node 참조가 낡았을 수 있어 다시 쓴다
            inoutListNode[nodeIndex]._count = 0;
            buildNode( inoutListNode, childBase, first, middle - first, inoutListOrder, listCentroid, padding );
            buildNode( inoutListNode, childBase + 1, middle, first + count - middle, inoutListOrder, listCentroid, padding );
        }

    private:
        vector<float3> _listSource;
        vector<float4> _listPacked;
        uint32         _triangleCount{ 0 };
        uint32         _nodeCount{ 0 };
        uint8          _bBuilt : 1;
    };

    /** @brief 표면 맞추기입니다. */
    class ConformModifier final : public MeshModifier
    {
    public:
        /** @brief 대상 칸의 꼴입니다. 저장 문서의 칸 이름 · 종류가 갈리므로 등록 id 마다 고정이다. */
        ENUM()
        enum class TargetCount : uint8
        {
            Single,   ///< 참조 하나 "Target"
            Multiple, ///< 참조 목록 "Targets"(최대 kMaxTargetCount 개)
        };

        static constexpr float32 kMaxTargetCount     = 16.0f;   ///< "Targets" 목록의 항목 수 상한
        static constexpr float32 kDefaultMaxDistance = 1000.0f; ///< "Max Distance" 의 기본값(m)

        explicit ConformModifier( TargetCount targetCount = TargetCount::Single )
            : MeshModifier()
            , _targetCount{
                  targetCount
        }
            , _targetParam{ addParam( makeTargetParam( targetCount ) ) }
            , _modeParam{ addParam( MeshModifierParamDef{ "Mode", MeshModifierParamType::Int, { static_cast<float32>( ConformMode::Closest ), static_cast<float32>( ConformMode::Normal ) }, float3{ 0.0f, 0.0f, 0.0f }, 1, "0 closest, 1 axis, 2 normal" }.withLayout( "Projection", "Projection mode: 0 closest point, 1 along the negative main axis, 2 along the negative normal" ) ) },
            _offsetParam{ addParam( MeshModifierParamDef{ "Offset", MeshModifierParamType::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Projection", "Distance kept above the target surface", "m" ) ) },
            _maxDistanceParam{ addParam( MeshModifierParamDef{ "Max Distance", MeshModifierParamType::Float, kFarDistanceRange, float3{ kDefaultMaxDistance, 0.0f, 0.0f } }.withLayout( "Projection", "Points farther than this from the target are left in place", "m" ) ) },
            _amountParam{ addParam( MeshModifierParamDef{ "Amount", MeshModifierParamType::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Projection", "Blend between the original shape (0) and the conformed shape (1)" ) ) }
        {
        }

        const utf8* getDescription() const override
        {
            return _targetCount == TargetCount::Single ? "Projects points onto the surface of another mesh object." : "Projects points onto the nearest surface among several mesh objects.";
        }

        /**
         * @brief 대상 삼각형을 모디파이어 공간으로 옮겨 BVH 로 지어 싣는다: float4(얻음, 삼각형 수, 노드 수) · 노드 표 · 삼각형 표.
         * @details 셰이더가 스택으로 BVH 를 훑는다(CPU `SurfaceBVH` 와 같은 질의: 최근접점 · 광선). 같은 삼각형이면 BVH 를 다시 짓지 않는다. 삼각형이 `kGPUTriangleLimit` 를 넘으면
         *          프로그램을 만들지 못하고(false) 미리보기가 CPU 경로로 돌아간다 - 거짓으로 일부만 싣지 않는다. 삼각형이 없으면 "못 얻었다" 한 칸만 싣는다(셰이더가 항등으로 둔다).
         */
        bool packGPUInputs( const MeshModifierContext& context, vector<float4>& outListValue ) const override
        {
            vector<float3> listTriangle;
            (void)collectTriangles( context, listTriangle );
            const size_t triangleCount = listTriangle.size() / 3;
            if ( triangleCount > kGPUTriangleLimit )
                return false;
            if ( triangleCount == 0 )
            {
                outListValue.push_back( float4{ 0.0f, 0.0f, 0.0f, 0.0f } );
                return true;
            }
            _gpuTable.assign( listTriangle );
            outListValue.push_back( float4{ 1.0f, static_cast<float32>( _gpuTable.getTriangleCount() ), static_cast<float32>( _gpuTable.getNodeCount() ), 0.0f } );
            outListValue.insert( outListValue.end(), _gpuTable.getPacked().begin(), _gpuTable.getPacked().end() );
            return true;
        }

        /**
         * @brief 메시 전체를 표면으로 옮깁니다(세기 × 선택 가중치로 섞음). 법선이 있으면 면 법선으로 다시 만듭니다.
         * @details 대상 삼각형은 `_surface` 가 BVH 로 가지고(같은 목록이면 지난번 BVH 를 쓴다), 정점은 덩어리로 나눠 병렬로 묻는다
         *          (정점 수 × 삼각형 수 전수 탐색이 아니다). 작업 관리자가 없으면 현재 스레드가 한 번에 돈다.
         */
        void applyToMesh( MeshModifierMesh& inoutMesh, const MeshModifierContext& context ) const override
        {
            vector<float3> listTriangle;
            if ( collectTriangles( context, listTriangle ) == false )
                return;
            const float32 amount = getFloat( _amountParam );
            if ( listTriangle.size() < 3 || amount <= 0.0f )
                return;
            (void)_surface.rebuildFromTriangles( listTriangle );

            const uint32  chunkCount = MeshModifier::computeChunkCount( inoutMesh.getVertexCount() );
            vector<uint8> listChunkMoved( chunkCount, 0 );
            ConformJob    job{};
            job._pSurface    = &_surface;
            job._pPosition   = inoutMesh._listPosition.data();
            job._pNormal     = inoutMesh.hasNormal() ? inoutMesh._listNormal.data() : nullptr;
            job._pWeights    = inoutMesh.hasWeight() ? inoutMesh._listWeight.data() : nullptr;
            job._pChunkMoved = listChunkMoved.data();
            job._vertexCount = inoutMesh.getVertexCount();
            job._mode        = static_cast<ConformMode>( getInt( _modeParam ) );
            MeshModifier::setComponent( job._axisDirection, context._axisIndex, -1.0f );
            job._offset      = getFloat( _offsetParam );
            job._maxDistance = getFloat( _maxDistanceParam );
            job._amount      = amount;
            MeshModifier::runBlocks( context.getTaskManager(), chunkCount, 2, SW_DELEGATE_METHOD( ParallelBlockDelegate, &ConformJob::run, &job ) );

            bool bMoved = false;
            for ( const uint8 chunkMoved : listChunkMoved )
            {
                bMoved = bMoved || chunkMoved != 0;
            }
            if ( bMoved && inoutMesh.hasNormal() )
                MeshModifier::computeFaceNormals( inoutMesh._listPosition, inoutMesh._listNormal );
        }

    private:
        /** @brief 표면 투영 방식입니다. */
        ENUM()
        enum class ConformMode : int32
        {
            Closest = 0, ///< 가장 가까운 표면 점
            Axis    = 1, ///< 주축 음의 방향 반직선
            Normal  = 2, ///< 정점 법선 음의 방향 반직선
        };

        /** @brief GPU 표면 맞추기가 싣는 삼각형 수의 상한입니다(프로그램 목록 한 구간: 노드 · 삼각형 합쳐 삼각형당 float4 약 3.5 개라 이 수에서 약 14 MB). */
        static constexpr uint32 kGPUTriangleLimit = 262144;

        /**
         * @brief `applyToMesh` 의 병렬 일입니다. 정점끼리 서로 읽지 않고 덩어리가 자기 정점만 쓰므로 직렬과 결과가 같다.
         * @details 워커가 건드리는 쓰기 대상(위치 · 덩어리 표시)은 `sw::vector::operator[]` 가 아니라 생 포인터로 가진다 - Debug 데이터 레이스 검출기는
         *          벡터 안의 서로 다른 칸 쓰기도 한 벡터의 동시 쓰기로 본다(`TransformJob` 과 같은 이유). 후보 버퍼는 덩어리 안에서 가진다.
         */
        struct ConformJob
        {
            const SurfaceBVH* _pSurface{ nullptr };
            float3*           _pPosition{ nullptr };   ///< 제자리에서 옮긴다
            const float3*     _pNormal{ nullptr };     ///< 없으면 nullptr(법선 방식은 주축 방향으로 대신한다)
            const float32*    _pWeights{ nullptr };    ///< 선택 가중치. 없으면 nullptr(모두 1)
            uint8*            _pChunkMoved{ nullptr }; ///< 덩어리마다 하나라도 옮겼는지(워커가 공유 플래그를 쓰지 않게 덩어리 칸에 쓴다)
            size_t            _vertexCount{ 0 };
            ConformMode       _mode{ ConformMode::Closest };
            float3            _axisDirection{ 0.0f, 0.0f, 0.0f };
            float32           _offset{ 0.0f };
            float32           _maxDistance{ 0.0f };
            float32           _amount{ 0.0f };

            void run( uint32 startChunk, uint32 endChunk ) const
            {
                const size_t       first = static_cast<size_t>( startChunk ) * MeshModifier::kChunkVertexCount;
                const size_t       last  = MathUtil::min( static_cast<size_t>( endChunk ) * MeshModifier::kChunkVertexCount, _vertexCount );
                vector<SlotHandle> listScratch;
                for ( size_t index = first; index < last; ++index )
                {
                    const float3 point     = _pPosition[index];
                    float3       direction = _axisDirection;
                    if ( _mode == ConformMode::Normal && _pNormal != nullptr )
                        direction = ( _pNormal[index] * -1.0f ).normalizedOr( _axisDirection, MathUtil::kEpsilon );
                    float3 target{ 0.0f, 0.0f, 0.0f };
                    if ( tryConformPoint( *_pSurface, point, direction, _mode, _offset, _maxDistance, listScratch, target ) == false )
                        continue;
                    const float32 weight                                  = _pWeights != nullptr ? _pWeights[index] : 1.0f;
                    _pPosition[index]                                     = float3::lerp( point, target, MathUtil::saturate( _amount * weight ) );
                    _pChunkMoved[index / MeshModifier::kChunkVertexCount] = 1;
                }
            }
        };

        /**
         * @brief BVH(`SurfaceBVH`)로 한 점을 표면에 맞춥니다. 표면 법선 쪽(원래 점이 있던 쪽)으로 @p offset 만큼 띄우고, 최대 거리 안에서 표면을 찾았으면 true 입니다.
         * @details 스크래치를 받는 질의는 상태를 바꾸지 않아 스레드마다 @p inoutListScratch 만 따로 가지면 여러 스레드가 같은 표면을 물을 수 있다.
         */
        [[nodiscard]] static bool tryConformPoint( const SurfaceBVH& surface, const float3& point, const float3& rayDirection, ConformMode mode, float32 offset,
                                                   float32 maxDistance, vector<SlotHandle>& inoutListScratch, float3& outPosition )
        {
            float3 bestPoint{ 0.0f, 0.0f, 0.0f };
            float3 bestNormal{ 0.0f, 1.0f, 0.0f };
            if ( mode == ConformMode::Closest )
            {
                const optional<SurfaceBVH::ClosestPoint> closest = surface.findClosestPoint( point, maxDistance, inoutListScratch );
                if ( closest.has_value() == false )
                    return false;
                bestPoint  = closest->_point;
                bestNormal = closest->_normal;
            }
            else
            {
                const optional<SurfaceBVH::RayHit> hit = surface.findNearestHit( point, rayDirection, maxDistance, inoutListScratch );
                if ( hit.has_value() == false )
                    return false;
                bestPoint  = point + rayDirection * hit->_distance;
                bestNormal = hit->_normal;
            }
            float3 normal = bestNormal.normalizedOr( float3::UnitY, MathUtil::kEpsilon );
            if ( normal.dot( point - bestPoint ) < 0.0f )
                normal = normal * -1.0f;
            outPosition = bestPoint + normal * offset;
            return true;
        }

        static MeshModifierParamDef makeTargetParam( TargetCount targetCount )
        {
            if ( targetCount == TargetCount::Single )
            {
                return MeshModifierParamDef{
                    "Target",
                    MeshModifierParamType::Reference,
                    { 0.0f, 0.0f },
                    float3{ 0.0f, 0.0f, 0.0f },
                    1,
                    "Mesh object"
                }
                    .withLayout( "Target", "Mesh object to conform onto" )
                    .withRequiredComponent( "MeshComponent" );
            }
            return MeshModifierParamDef{
                "Targets",
                MeshModifierParamType::ReferenceList,
                { 0.0f, kMaxTargetCount },
                float3{ 0.0f, 0.0f, 0.0f },
                1,
                "Mesh objects"
            }
                .withLayout( "Targets", "Mesh objects to conform onto; the nearest surface among all of them wins, and unresolved names are skipped" )
                .withRequiredComponent( "MeshComponent" );
        }

        /** @brief 참조 메시의 삼각형을 모디파이어 공간으로 모아 @p inoutList 뒤에 붙입니다. 못 찾으면 false 입니다. */
        [[nodiscard]] static bool tryAppendTriangles( const MeshModifierContext& context, const string& reference, vector<float3>& inoutList )
        {
            const IMeshModifierInputs* pInputs = context.getInputs();
            if ( pInputs == nullptr || reference.empty() )
                return false;
            vector<float3> listWorld;
            if ( pInputs->tryGetMeshTriangles( reference, listWorld ) == false )
                return false;
            const size_t count = listWorld.size() - listWorld.size() % 3;
            for ( size_t index = 0; index < count; ++index )
            {
                inoutList.push_back( float3::transform( listWorld[index], context._worldToModifier ) );
            }
            return count > 0;
        }

        /** @brief 대상 삼각형을 모디파이어 공간으로 모읍니다. 못 찾은 대상은 건너뛰고 남은 대상만 쓴다. 하나라도 얻었으면 true 입니다. */
        bool collectTriangles( const MeshModifierContext& context, vector<float3>& outListTriangle ) const
        {
            if ( _targetCount == TargetCount::Single )
                return tryAppendTriangles( context, getText( _targetParam ), outListTriangle );
            bool bFound = false;
            for ( const string& target : getParamValue( _targetParam )._listText )
            {
                bFound = tryAppendTriangles( context, target, outListTriangle ) || bFound;
            }
            return bFound;
        }

    private:
        TargetCount             _targetCount;
        uint32                  _targetParam;
        uint32                  _modeParam;
        uint32                  _offsetParam;
        uint32                  _maxDistanceParam;
        uint32                  _amountParam;
        mutable ConformGPUTable _gpuTable; ///< GPU 프로그램에 싣는 BVH 캐시(같은 삼각형이면 다시 짓지 않는다)
        mutable SurfaceBVH      _surface;  ///< 대상 삼각형이 안 바뀌면 BVH 를 다시 만들지 않는다(같은 인스턴스를 두 스레드에서 동시에 적용하지 않는다)
    };

    namespace
    {
        unique_ptr<MeshModifier> createConformMulti()
        {
            return make_unique<ConformModifier>( ConformModifier::TargetCount::Multiple );
        }
    } // namespace

    SW_GAME_MESH_MODIFIER( ConformModifier, "conform", "Conform", "Surface", SW_MODIFIER_CONFORM );
    const MeshModifierRegistration s_conformMultiRegistration{ "conformmulti", "Conform Multi", "Surface", &createConformMulti, SW_MODIFIER_CONFORM_MULTI };
} // namespace sw::editor

#include "ConformModifier.cpp.gen.inl"
