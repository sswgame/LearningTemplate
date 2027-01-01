/**
 * @file TestGPUSpanPoolUpload.cpp
 * @brief GPU 구간 풀을 쓰는 곳 넷(정점 풀 · 모프 풀의 모프 구간과 스킨 원본 · 정점 애니메이션 풀)이 같은 입력열에서 올리는 바이트와 다시 꾸리는 횟수입니다.
 * @details 기대 값은 구간 풀을 하나로 합치기 전 코드에서 손으로 셌다(용량 = 살아 있는 양 × 1.5 를 최소 · 상한으로 자른 값, 펜스는 끝내지 않아 돌려준 구간은 대기에 남는다).
 *          합친 뒤에도 같아야 한다. 디바이스는 가짜(`test::FakeRHIDevice`)이고 바이트는 받아들인 `updateBufferRegions` 의 합이다.
 *          정점 풀 테스트의 메시는 프록시가 없어 CPU 정점 · 인덱스를 스테이징으로 올린다. 스킨 원본은 프록시에서 GPU 복사라 먼저 프록시를 만들고, 내용을 보려면 복사를 적용한다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Scene/AnimationSkinAllocation.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Scene/GPUDeformPool.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshVertexPool.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Renderer/Scene/GPUVertexAnimationPool.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshTestShapes.h"
#include "Unit/Engine/Rendering/Graphics/RHI/ContentRecordingRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUMeshVertexPoolTestAccess.h"

#include "shared/mesh/dynamic_position_math.hlsli"

#include <algorithm>

SW_TEST_FILE_BEGIN( TestGPUSpanPoolUpload )

using namespace sw;

namespace
{
    struct GPUSpanPoolUploadTestUtil
    {
        static constexpr uint32 kVertexCount     = 64u;
        static constexpr uint32 kMaxPoolVertices = 4u * 1024u * 1024u;

        /** @brief 정점 @p vertexCount 개, 삼각형 하나를 그리는 Packed 메시 @p count 개입니다. */
        static vector<shared_ptr<Mesh>> makeMeshes( uint32 count, uint32 vertexCount = kVertexCount )
        {
            vector<shared_ptr<Mesh>> listMesh;
            for ( uint32 index = 0; index < count; ++index )
            {
                listMesh.push_back( test::MeshTestShapes::makeWideMesh( vertexCount ) );
            }
            return listMesh;
        }

        static vector<Mesh*> toPointers( const vector<shared_ptr<Mesh>>& listMesh )
        {
            vector<Mesh*> listPointer;
            for ( const shared_ptr<Mesh>& mesh : listMesh )
            {
                listPointer.push_back( mesh.get() );
            }
            return listPointer;
        }

        /** @brief 스킨드 메시 없이 모프 메시 @p listMesh 만으로 모프 풀을 맞춥니다. */
        static void updateMorphOnly( GPUDeformPool& pool, const RHIUploadPhase& phase, const vector<Mesh*>& listMesh )
        {
            pool.update( phase, listMesh, vector<Mesh*>{}, vector<AnimationSkinAllocationKey>{}, vector<uint32>{}, vector<uint8>{}, kMaxPoolVertices );
        }

        /** @brief 앞 · 뒷면이 원천 @p sourceCount 개를 나눠 쓰고 위치만 받은 동적 메시(천)입니다. UV x 는 정점 번호이고, 원천 수가 같으면 위상도 같다. */
        static shared_ptr<Mesh> makeClothMesh( uint32 sourceCount )
        {
            constexpr uint32   kVerticesPerPoint = 2u;
            vector<MeshVertex> listVertex( static_cast<size_t>( sourceCount ) * kVerticesPerPoint );
            vector<float3>     listPosition( sourceCount );
            for ( size_t index = 0; index < listVertex.size(); ++index )
            {
                listVertex[index]._arrUV[0] = static_cast<float32>( index );
            }
            for ( uint32 index = 0; index < sourceCount; ++index )
            {
                const float32 value = static_cast<float32>( index );
                listPosition[index] = float3{ value, value * 0.5f + 1.0f, 2.0f - value * 0.25f };
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            mesh->enableGPUNormalRebuild();
            SW_EXPECT_TRUE( mesh->setDynamicVertices( listVertex ) );
            // 축마다 배율이 다르고 돌고 옮긴 행렬이라 열 하나가 바뀌어도 드러난다.
            const float4x4 sourceToMesh = float4x4::makeTrs( float3{ 5.0f, -3.0f, static_cast<float32>( sourceCount ) }, quaternion{ 0.0f, 0.6f, 0.0f, 0.8f }, float3{ 1.0f, 2.0f, 0.5f } );
            SW_EXPECT_TRUE( mesh->setDynamicPositions( listPosition, sourceToMesh ) );
            return mesh;
        }

        /** @brief 천 @p listMesh 로 모프 풀 한 프레임(집합 → 프로그램 표 → 위치)을 돌립니다. */
        static void updateCloths( GPUDeformPool& pool, const RHIUploadPhase& phase, const vector<shared_ptr<Mesh>>& listMesh )
        {
            updateMorphOnly( pool, phase, toPointers( listMesh ) );
            pool.updateDeformPrograms( phase );
            vector<GPUDynamicMesh> listDynamic;
            for ( const shared_ptr<Mesh>& mesh : listMesh )
            {
                listDynamic.push_back( GPUDynamicMesh{ mesh.get(), mesh->getDynamicVertices() } );
            }
            pool.uploadDynamicVertices( phase.getDevice(), listDynamic );
        }

        /** @brief 메시마다 렌더 프록시를 @p device 에 만듭니다(스킨 원본은 거기서 복사한다). 이미 있으면 그대로다. */
        static void createProxies( IRHIDevice& device, const vector<Mesh*>& listMesh )
        {
            for ( Mesh* pMesh : listMesh )
            {
                SW_EXPECT_TRUE( pMesh->getRenderData().initRHI( &device ) );
            }
        }

        /** @brief 풀에 쌓인 복사를 기록하고 @p device 의 내용에 적용합니다. @return 기록한 복사 수입니다. */
        static size_t applyPendingCopies( GPUDeformPool& pool, test::ContentRecordingRHIDevice& device )
        {
            test::FakeRHICommandList list{ 0 };
            pool.recordPendingCopies( list, device );
            device.applyCopies( list );
            return list._listBufferCopy.size();
        }

        /** @brief 메시 하나의 정점 애니메이션 테이블 단어 수(머리 + 원소)입니다. */
        static uint64 getTableWords( const Mesh& mesh )
        {
            return shaderslot::kVertexAnimationHeaderWords + static_cast<uint64>( mesh.findVertexAnimation()->_listFrameVertex.size() ) * shaderslot::kVertexAnimationWordsPerElement;
        }
    };
    using Util = GPUSpanPoolUploadTestUtil;

    using test::ContentRecordingRHIDevice;

    /** @brief 스킨 원본의 채우기를 직렬로 셌을 값과 견주는 도구입니다. 메시의 모든 값이 정점 번호로 정해져 구간이 섞이면 어긋난다. */
    struct SkinFillTestUtil
    {
        static constexpr uint32 kTagStride = 100000u;

        /** @brief 그릴 정점 번호 @p drawIndex 의 레스트 위치 x 입니다(원본 @p tag 마다 다르다). */
        static float32 getRestX( uint32 tag, uint32 drawIndex ) { return static_cast<float32>( tag * kTagStride + drawIndex ); }

        static MeshSkinVertex makeSkinVertex( uint32 drawIndex )
        {
            MeshSkinVertex skin{};
            skin._arrWeight[0] = static_cast<float32>( 1u + drawIndex );
            skin._arrJoint[0]  = static_cast<uint16>( drawIndex % 2u );
            return skin;
        }

        /**
         * @brief 스킨드 메시를 만듭니다. 정점 @p vertexCount 개에 모프 타깃 @p targetCount 개, 또는 낮은 단계 정점 @p lodVertexCount 개(모프와 낮은 단계는 같이 둘 수 없다).
         * @details 가중치 · 본 번호는 그릴 정점 번호에서, 차이는 (타깃 · 정점)에서 값이 정해진다. 타깃은 정점을 올림차순 · 내림차순으로 번갈아 훑고, 11 의 배수 정점은 한 타깃에서 차이가 둘이다.
         */
        static shared_ptr<Mesh> makeSkinMesh( uint32 tag, uint32 vertexCount, uint32 lodVertexCount, uint32 targetCount )
        {
            vector<MeshVertex>     listVertex( vertexCount );
            vector<MeshSkinVertex> listSkin( vertexCount );
            for ( uint32 index = 0; index < vertexCount; ++index )
            {
                listVertex[index]._arrPosition[0] = getRestX( tag, index );
                listVertex[index]._arrNormal[2]   = 1.0f;
                listSkin[index]                   = makeSkinVertex( index );
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            SW_EXPECT_TRUE( mesh->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2 } ) );
            MeshSkinBinding binding = MeshSkinBinding::makeIdentity( 2u );
            for ( uint32 bone = 0; bone < 2u; ++bone )
            {
                binding._listInverseBind[bone]._41 = getRestX( tag, bone ); // 원본 · 본마다 다른 이동
                binding._listInverseBind[bone]._42 = -1.0f;
            }
            SW_EXPECT_TRUE( mesh->setSkin( std::move( listSkin ), std::move( binding ) ) );
            if ( lodVertexCount > 0 )
            {
                MeshLODLevel level{};
                level._listVertex.resize( lodVertexCount );
                level._listSkinVertex.resize( lodVertexCount );
                for ( uint32 index = 0; index < lodVertexCount; ++index )
                {
                    level._listVertex[index]._arrPosition[0] = getRestX( tag, vertexCount + index );
                    level._listVertex[index]._arrNormal[2]   = 1.0f;
                    level._listSkinVertex[index]             = makeSkinVertex( vertexCount + index );
                }
                MeshTangentBuilder::computeTangents( level._listVertex );
                level._listIndex = { 0, 1, 2 };
                level._error     = 0.5f;
                vector<MeshLODLevel> listLevel;
                listLevel.push_back( std::move( level ) );
                SW_EXPECT_TRUE( mesh->setLODs( std::move( listLevel ) ) );
            }
            if ( targetCount > 0 )
            {
                vector<MeshMorphTarget> listTarget( targetCount );
                for ( uint32 targetIndex = 0; targetIndex < targetCount; ++targetIndex )
                {
                    for ( uint32 step = 0; step < vertexCount; ++step )
                    {
                        const uint32 vertexIndex = targetIndex % 2u == 1u ? vertexCount - 1u - step : step;
                        if ( ( vertexIndex * 7u + targetIndex ) % 5u != 0u )
                            continue;
                        const float32 x = static_cast<float32>( targetIndex * kTagStride + vertexIndex );
                        const float3 position{ x, 0.0f, 0.0f };
                        listTarget[targetIndex]._listDelta.push_back( MeshMorphTarget::Delta{ vertexIndex, position, float3{} } );
                        if ( vertexIndex % 11u == 0u )
                            listTarget[targetIndex]._listDelta.push_back( MeshMorphTarget::Delta{ vertexIndex, position, float3{ 1.0f, 0.0f, 0.0f } } );
                    }
                }
                SW_EXPECT_TRUE( mesh->setMorphTargets( std::move( listTarget ) ) );
            }
            SW_EXPECT_TRUE( mesh->hasSkin() );
            return mesh;
        }

        /** @brief 메시마다 올라간 레스트 · 역 바인드 · 가중치 · 차이가 메시에서 직접 센 값(정점별로 모은 차이, 정점 안은 타깃 · 차이 차례)과 같은지 봅니다. */
        static void expectSource( const ContentRecordingRHIDevice& device, RHIBufferHandle restBuffer, RHIBufferHandle weightBuffer, const GPUSkinInstanceRow& row, const Mesh& mesh )
        {
            constexpr size_t kWeightStride = shaderslot::kSkinFloat4PerVertex * sizeof( float4 );
            const uint32     vertexCount   = mesh.getVertexCount();
            const uint32     drawCount     = mesh.getDrawVertexCount();
            SW_REQUIRE_TRUE( device.getContentBytes( restBuffer ) >= static_cast<size_t>( row._restBase + drawCount ) * sizeof( GPUMorphVertex ) );
            SW_REQUIRE_TRUE( device.getContentBytes( weightBuffer ) >= static_cast<size_t>( row._sourceBase + drawCount ) * kWeightStride );

            struct ExpectedDelta
            {
                uint32  _target;
                float32 _x;
                float32 _normalX;
            };
            vector<vector<ExpectedDelta>> listByVertex( vertexCount );
            uint32                        deltaTotal = 0;
            for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( mesh.getMorphTargets().size() ); ++targetIndex )
            {
                for ( const MeshMorphTarget::Delta& delta : mesh.getMorphTargets()[targetIndex]._listDelta )
                {
                    listByVertex[delta._vertexIndex].push_back( ExpectedDelta{ targetIndex, delta._position._x, delta._normal._x } );
                    ++deltaTotal;
                }
            }
            SW_REQUIRE_TRUE( device.getContentBytes( restBuffer ) >= static_cast<size_t>( row._deltaBase + deltaTotal ) * sizeof( GPUMorphVertex ) );
            const vector<float4x4>& listInverseBind = mesh.getSkinBinding()._listInverseBind;
            SW_EXPECT_EQUAL( row._inverseBindBase + static_cast<uint32>( listInverseBind.size() ), row._deltaBase ); // 역 바인드 바로 뒤가 차이다
            for ( size_t bone = 0; bone < listInverseBind.size(); ++bone )
            {
                const GPUMorphVertex expected{ listInverseBind[bone].getColumn( 0 ), listInverseBind[bone].getColumn( 1 ), listInverseBind[bone].getColumn( 2 ) };
                const GPUMorphVertex stored = device.read<GPUMorphVertex>( restBuffer, ( row._inverseBindBase + bone ) * sizeof( GPUMorphVertex ) );
                SW_EXPECT_EQUAL( 0, Memory::compare( &expected, &stored, sizeof( GPUMorphVertex ) ) );
            }

            const Mesh::CPUView cpuView = mesh.getCPUView();
            uint32            start   = 0;
            for ( uint32 drawIndex = 0; drawIndex < drawCount; ++drawIndex )
            {
                const MeshVertex&    vertex = drawIndex < vertexCount ? cpuView.getVertices()[drawIndex] : cpuView.getLODVertices()[drawIndex - vertexCount];
                const GPUMorphVertex rest   = device.read<GPUMorphVertex>( restBuffer, static_cast<size_t>( row._restBase + drawIndex ) * sizeof( GPUMorphVertex ) );
                SW_EXPECT_EQUAL( vertex._arrPosition[0], rest._position._x );

                const size_t weightOffset = static_cast<size_t>( row._sourceBase + drawIndex ) * kWeightStride;
                const float4 weight       = device.read<float4>( weightBuffer, weightOffset );
                const float4 joint        = device.read<float4>( weightBuffer, weightOffset + sizeof( float4 ) );
                const float4 range        = device.read<float4>( weightBuffer, weightOffset + 2u * sizeof( float4 ) );
                SW_EXPECT_EQUAL( static_cast<float32>( 1u + drawIndex ), weight._x );
                SW_EXPECT_EQUAL( static_cast<float32>( drawIndex % 2u ), joint._x );
                const uint32 expectedCount = drawIndex < vertexCount ? static_cast<uint32>( listByVertex[drawIndex].size() ) : 0u;
                SW_EXPECT_EQUAL( drawIndex < vertexCount ? static_cast<float32>( start ) : 0.0f, range._x );
                SW_EXPECT_EQUAL( static_cast<float32>( expectedCount ), range._y );
                for ( uint32 deltaIndex = 0; deltaIndex < expectedCount; ++deltaIndex )
                {
                    const ExpectedDelta& expected = listByVertex[drawIndex][deltaIndex];
                    const GPUMorphVertex delta    = device.read<GPUMorphVertex>( restBuffer, static_cast<size_t>( row._deltaBase + start + deltaIndex ) * sizeof( GPUMorphVertex ) );
                    SW_EXPECT_EQUAL( expected._x, delta._position._x );
                    SW_EXPECT_EQUAL( static_cast<float32>( expected._target ), delta._position._w );
                    SW_EXPECT_EQUAL( expected._normalX, delta._normal._x );
                }
                start += expectedCount;
            }
        }

        /** @brief 메시 목록을 한 갱신에 올리고 줄 i 가 메시 i 의 값과 같은지 봅니다. */
        static void expectFilledTogether( const vector<shared_ptr<Mesh>>& listOwned )
        {
            ContentRecordingRHIDevice    device;
            const RHIUploadPhase         phase = RHIUploadPhaseTestAccess::open( device );
            vector<Mesh*>                listMesh;
            vector<AnimationSkinAllocationKey> listSlot;
            vector<uint32>               listLOD;
            for ( uint32 index = 0; index < static_cast<uint32>( listOwned.size() ); ++index )
            {
                listMesh.push_back( listOwned[index].get() );
                listSlot.push_back( AnimationSkinAllocationKey{ index, 0u } );
                listLOD.push_back( kInvalidPoolBase );
            }
            Util::createProxies( device, listMesh );
            GPUDeformPool pool;
            pool.update( phase, vector<Mesh*>{}, listMesh, listSlot, listLOD, vector<uint8>( listMesh.size(), SW_FALSE ), Util::kMaxPoolVertices );
            (void)Util::applyPendingCopies( pool, device );
            const RHIBufferHandle restBuffer     = pool.getSkinRestBuffer()._buffer;
            const RHIBufferHandle weightBuffer   = pool.getSkinWeightBuffer()._buffer;
            const RHIBufferHandle instanceBuffer = pool.getSkinInstanceBuffer()._buffer;
            SW_REQUIRE_TRUE( device.getContentBytes( instanceBuffer ) >= listOwned.size() * sizeof( GPUSkinInstanceRow ) );
            for ( uint32 index = 0; index < static_cast<uint32>( listOwned.size() ); ++index )
            {
                const GPUSkinInstanceRow row = device.read<GPUSkinInstanceRow>( instanceBuffer, index * sizeof( GPUSkinInstanceRow ) );
                expectSource( device, restBuffer, weightBuffer, row, *listOwned[index] );
            }
            pool.release( &device );
        }
    };

    /** @brief 스킨 원본이 들고 나며 자라는 풀입니다. 복사는 `recordCopies` 를 부를 때만 GPU 내용에 들어간다(부르지 않으면 그리지 않은 프레임이다). */
    struct GrowingSkinPool
    {
        ContentRecordingRHIDevice _device;
        GPUDeformPool             _pool;

        void update( const vector<shared_ptr<Mesh>>& listOwned )
        {
            const RHIUploadPhase               phase = RHIUploadPhaseTestAccess::open( _device );
            vector<AnimationSkinAllocationKey> listSlot;
            for ( uint32 index = 0; index < static_cast<uint32>( listOwned.size() ); ++index )
            {
                listSlot.push_back( AnimationSkinAllocationKey{ index, 0u } );
            }
            const vector<Mesh*> listMesh = Util::toPointers( listOwned );
            Util::createProxies( _device, listMesh );
            _pool.update( phase, vector<Mesh*>{}, listMesh, listSlot, vector<uint32>( listOwned.size(), kInvalidPoolBase ), vector<uint8>( listOwned.size(), SW_FALSE ),
                          Util::kMaxPoolVertices );
        }

        /** @brief 쌓인 복사를 기록하고 내용에 적용합니다. @return 기록한 복사 수입니다. */
        size_t recordCopies() { return Util::applyPendingCopies( _pool, _device ); }

        /** @brief 구간 하나의 바이트가 두 풀에서 같은지 봅니다. */
        static void expectSameBytes( const GrowingSkinPool& first, RHIBufferHandle firstBuffer, uint32 firstBase, const GrowingSkinPool& second, RHIBufferHandle secondBuffer, uint32 secondBase,
                                     uint32 elementCount )
        {
            const size_t sizeBytes   = static_cast<size_t>( elementCount ) * sizeof( GPUMorphVertex );
            const size_t firstStart  = static_cast<size_t>( firstBase ) * sizeof( GPUMorphVertex );
            const size_t secondStart = static_cast<size_t>( secondBase ) * sizeof( GPUMorphVertex );
            SW_REQUIRE_TRUE( first._device.getContentBytes( firstBuffer ) >= firstStart + sizeBytes );
            SW_REQUIRE_TRUE( second._device.getContentBytes( secondBuffer ) >= secondStart + sizeBytes );
            const uint8* const pFirst = first._device._mapContent.find( firstBuffer )->second.data() + firstStart;
            SW_EXPECT_TRUE( std::equal( pFirst, pFirst + sizeBytes, second._device._mapContent.find( secondBuffer )->second.data() + secondStart ) );
        }

        /** @brief 원본마다의 레스트 · 역 바인드 · 차이 · 가중치 바이트가 새 풀에 한 번에 올린 것과 같은지 봅니다. 프록시는 한 장치의 것이라 새 장치로 옮긴다(다음 `update` 가 다시 만든다). */
        void expectSameAsFreshPool( const vector<shared_ptr<Mesh>>& listOwned )
        {
            for ( const shared_ptr<Mesh>& mesh : listOwned )
            {
                mesh->getRenderData().releaseRHI( &_device );
            }
            GrowingSkinPool fresh;
            fresh.update( listOwned );
            (void)fresh.recordCopies();
            for ( uint32 index = 0; index < static_cast<uint32>( listOwned.size() ); ++index )
            {
                const Mesh&              mesh     = *listOwned[index];
                const GPUSkinInstanceRow row      = _device.read<GPUSkinInstanceRow>( _pool.getSkinInstanceBuffer()._buffer, index * sizeof( GPUSkinInstanceRow ) );
                const GPUSkinInstanceRow freshRow = fresh._device.read<GPUSkinInstanceRow>( fresh._pool.getSkinInstanceBuffer()._buffer, index * sizeof( GPUSkinInstanceRow ) );
                uint32                   bindDeltaCount = mesh.getSkinBoneCount();
                for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
                {
                    bindDeltaCount += static_cast<uint32>( target._listDelta.size() );
                }
                const RHIBufferHandle rest        = _pool.getSkinRestBuffer()._buffer;
                const RHIBufferHandle weight      = _pool.getSkinWeightBuffer()._buffer;
                const RHIBufferHandle freshRest   = fresh._pool.getSkinRestBuffer()._buffer;
                const RHIBufferHandle freshWeight = fresh._pool.getSkinWeightBuffer()._buffer;
                expectSameBytes( *this, rest, row._restBase, fresh, freshRest, freshRow._restBase, mesh.getDrawVertexCount() );
                expectSameBytes( *this, rest, row._inverseBindBase, fresh, freshRest, freshRow._inverseBindBase, bindDeltaCount );
                expectSameBytes( *this, weight, row._sourceBase, fresh, freshWeight, freshRow._sourceBase, mesh.getDrawVertexCount() );
                SkinFillTestUtil::expectSource( _device, rest, weight, row, mesh );
            }
            fresh._pool.release( &fresh._device );
        }
    };

    /** @brief 스킨 인스턴스 예산 테스트의 입력입니다 — 정점 `kVertexCount` 개의 스킨드 메시 셋이 칸 0 · 1 · 2 를 모든 단계로 그린다(인스턴스 하나가 결과 정점 `kVertexCount` 개). */
    struct SkinBudgetTestInput
    {
        static constexpr uint32 kInstanceCount = 3u;

        vector<shared_ptr<Mesh>>           _listOwned;
        vector<Mesh*>                      _listMesh;
        vector<AnimationSkinAllocationKey> _listSlot;
        vector<uint32>                     _listLOD;

        static SkinBudgetTestInput make()
        {
            SkinBudgetTestInput input;
            input._listOwned = Util::makeMeshes( kInstanceCount );
            for ( uint32 index = 0; index < kInstanceCount; ++index )
            {
                SW_EXPECT_TRUE( input._listOwned[index]->setSkin( vector<MeshSkinVertex>( Util::kVertexCount ), MeshSkinBinding::makeIdentity( 2u ) ) );
                input._listMesh.push_back( input._listOwned[index].get() );
                input._listSlot.push_back( AnimationSkinAllocationKey{ index, 0u } );
                input._listLOD.push_back( kInvalidPoolBase );
            }
            return input;
        }

        void update( GPUDeformPool& pool, const RHIUploadPhase& phase, const vector<uint8>& listOptional, uint32 budgetVertices ) const
        {
            Util::createProxies( phase.getDevice(), _listMesh );
            pool.update( phase, vector<Mesh*>{}, _listMesh, _listSlot, _listLOD, listOptional, budgetVertices );
        }
    };
} // namespace

/**
 * @brief [GPUSpanPoolUploadTest] 정점 풀: 메시 0 → 2000(한 프레임에 하나씩), 셀 교체 둘, 가득 참에서 올린 바이트와 다시 꾸린 횟수
 * @details 메시 하나는 정점 64 · 인덱스 3 이다. 첫 용량 65536 에 1024 개가 들고, 1025 번째에 98400, 1538 번째에 147648 로 다시 꾸린다(셋).
 *          다시 꾸린 프레임도 새 메시만 올린다. 옛 메시는 정점 · 인덱스 모두 옛 풀에서 GPU 복사라 바이트가 없다.
 *          셀 교체: 빈 꼬리 19648 정점(307 개)에 200 개가 들고, 다음 200 개는 앞 교체의 구간이 펜스를 기다려 107 개만 남아 192000 으로 다시 꾸린다.
 *          가득 참: 상한 65536 에 1100 개를 한 번에 넣으면 1024 개만 든다. 같은 목록의 다음 프레임은 아무것도 하지 않는다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, VertexPoolUploadBytesAndRepacks )
{
    test::FakeRHIDevice device;
    const uint64        vertexBytes = static_cast<uint64>( Util::kVertexCount ) * ( constant::render::kMeshPositionStride + constant::render::MeshVertexTable::getMeshAttributeStride( MeshVertexFormat::Packed ) );
    const uint64        indexBytes  = 2u * 4u * uint64{ sizeof( uint16 ) }; // 인덱스 셋을 복사 정렬(4 바이트)로 올린 구간 — 그릴 인덱스 · 깊이 전용 인덱스 버퍼에 하나씩
    const uint64        meshBytes   = vertexBytes + indexBytes;

    vector<shared_ptr<Mesh>> listOwned = Util::makeMeshes( 2000 );
    vector<Mesh*>            listMesh;
    GPUMeshVertexPool        pool{ MeshVertexFormat::Packed };
    uint32                   repackCount = 0;
    RHIBufferHandle          lastBuffer{ 0 };
    const auto               countRepack = [&]()
    {
        if ( pool.getVertexBuffer() != lastBuffer )
            ++repackCount;
        lastBuffer = pool.getVertexBuffer();
    };

    for ( const shared_ptr<Mesh>& mesh : listOwned )
    {
        listMesh.push_back( mesh.get() );
        SW_REQUIRE_TRUE( pool.update( &device, listMesh, Util::kMaxPoolVertices ) );
        countRepack();
    }
    SW_EXPECT_EQUAL( 3u, repackCount );
    SW_EXPECT_EQUAL( 147648u, GPUMeshVertexPoolTestAccess::getCapacity( pool ) );
    SW_EXPECT_EQUAL( 2000u * meshBytes, device._bufferUpdateBytes );

    // 셀 교체 둘 — 앞 200 개를 새 200 개로, 다시 그다음 200 개를 새 200 개로.
    for ( uint32 swap = 0; swap < 2; ++swap )
    {
        const uint64                   bytesBefore = device._bufferUpdateBytes;
        const vector<shared_ptr<Mesh>> listNew     = Util::makeMeshes( 200 );
        for ( uint32 index = 0; index < 200; ++index )
        {
            listMesh[swap * 200u + index] = listNew[index].get();
        }
        listOwned.insert( listOwned.end(), listNew.begin(), listNew.end() );
        SW_REQUIRE_TRUE( pool.update( &device, listMesh, Util::kMaxPoolVertices ) );
        countRepack();
        SW_EXPECT_EQUAL( 200u * meshBytes, device._bufferUpdateBytes - bytesBefore );
    }
    SW_EXPECT_EQUAL( 4u, repackCount );
    SW_EXPECT_EQUAL( 192000u, GPUMeshVertexPoolTestAccess::getCapacity( pool ) );
    pool.release( &device );

    // 가득 참.
    SW_EXPECT_LOG( "GPUMeshVertexPool.VertexPoolFullVertices" );
    const vector<shared_ptr<Mesh>> listFull        = Util::makeMeshes( 1100 );
    const vector<Mesh*>            listFullPointer = Util::toPointers( listFull );
    GPUMeshVertexPool              fullPool{ MeshVertexFormat::Packed };
    const uint64                   bytesBefore = device._bufferUpdateBytes;
    SW_REQUIRE_TRUE( fullPool.update( &device, listFullPointer, 65536u ) );
    SW_EXPECT_EQUAL( 65536u, GPUMeshVertexPoolTestAccess::getCapacity( fullPool ) );
    SW_EXPECT_EQUAL( 1024u * Util::kVertexCount, GPUMeshVertexPoolTestAccess::getVertexCount( fullPool ) );
    SW_EXPECT_EQUAL( 1024u * meshBytes, device._bufferUpdateBytes - bytesBefore );
    const RHIBufferHandle fullBuffer = fullPool.getVertexBuffer();
    SW_EXPECT_FALSE( fullPool.update( &device, listFullPointer, 65536u ) );
    SW_EXPECT_EQUAL( fullBuffer, fullPool.getVertexBuffer() );
    SW_EXPECT_EQUAL( 1024u * meshBytes, device._bufferUpdateBytes - bytesBefore );
    fullPool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀: 메시 0 → 2000(한 프레임에 하나씩)과 셀 교체에서 올린 바이트와 다시 꾸린 횟수
 * @details 메시 하나는 정점 64, 레스트 정점 하나는 48 B 다. 최소 용량 4096 에서 시작해 1.5 배씩 열 번 다시 꾸린다(메시 1 · 65 · 98 · 148 · 223 · 335 · 503 · 755 · 1133 · 1700 번째).
 *          다시 꾸리면 레스트 버퍼를 새로 만들어 용량 전체를 한 번 올린다(첫 내용은 만들기에 싣지 않는다). 나머지 1990 개는 자기 구간만 올린다.
 *          용량 합 480256 정점. 셀 교체는 빈 꼬리 35200 정점에 200 개가 들어 그 구간만 올린다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, MorphPoolUploadBytesAndRepacks )
{
    test::FakeRHIDevice  device;
    const RHIUploadPhase phase     = RHIUploadPhaseTestAccess::open( device );
    const uint64         restBytes = uint64{ sizeof( GPUMorphVertex ) };

    vector<shared_ptr<Mesh>> listOwned = Util::makeMeshes( 2000 );
    vector<Mesh*>            listMesh;
    GPUDeformPool         pool;
    uint32                   repackCount  = 0;
    uint32                   lastCapacity = 0;
    const auto               countRepack  = [&]()
    {
        if ( pool.getMorphVertexCount() != lastCapacity )
            ++repackCount;
        lastCapacity = pool.getMorphVertexCount();
    };

    for ( const shared_ptr<Mesh>& mesh : listOwned )
    {
        listMesh.push_back( mesh.get() );
        Util::updateMorphOnly( pool, phase, listMesh );
        countRepack();
    }
    SW_EXPECT_EQUAL( 10u, repackCount );
    SW_EXPECT_EQUAL( 163200u, pool.getMorphVertexCount() );
    SW_EXPECT_EQUAL( 480256u * restBytes + 1990u * Util::kVertexCount * restBytes, device._bufferUpdateBytes );

    const uint64                   bytesBefore = device._bufferUpdateBytes;
    const vector<shared_ptr<Mesh>> listNew     = Util::makeMeshes( 200 );
    for ( uint32 index = 0; index < 200; ++index )
    {
        listMesh[index] = listNew[index].get();
    }
    Util::updateMorphOnly( pool, phase, listMesh );
    countRepack();
    SW_EXPECT_EQUAL( 10u, repackCount );
    SW_EXPECT_EQUAL( 200u * Util::kVertexCount * restBytes, device._bufferUpdateBytes - bytesBefore );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀: 같은 용량으로 다시 꾸려도 레스트 버퍼를 새로 만든다 — 펜스를 기다리던 반납 구간을 덮지 않는다
 * @details 메시 40 개(2560 정점)는 최소 용량 4096 에 든다. 40 개를 모두 새 메시로 바꾸면 옛 구간은 펜스 대기 중이라 남은 1536 정점에 다 들지 못해 다시 꾸린다.
 *          새 용량도 4096 이라 옛 버퍼에 들어가지만, 옛 버퍼를 그대로 쓰면 앞 프레임이 아직 읽는 옛 구간을 0 번부터 덮는다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, MorphPoolRepackAllocatesANewRestBuffer )
{
    test::FakeRHIDevice  device;
    const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );

    const vector<shared_ptr<Mesh>> listOld = Util::makeMeshes( 40 );
    vector<Mesh*>                  listMesh;
    GPUDeformPool               pool;
    for ( const shared_ptr<Mesh>& mesh : listOld )
    {
        listMesh.push_back( mesh.get() );
        Util::updateMorphOnly( pool, phase, listMesh );
    }
    SW_REQUIRE_EQUAL( 4096u, pool.getMorphVertexCount() );
    const RHIBufferHandle oldRest = pool.getRestBuffer()._buffer;

    const vector<shared_ptr<Mesh>> listNew = Util::makeMeshes( 40 );
    Util::updateMorphOnly( pool, phase, Util::toPointers( listNew ) );
    SW_EXPECT_EQUAL( 4096u, pool.getMorphVertexCount() ); // 새 용량이 옛 버퍼에 들어가는 경우다
    SW_EXPECT_TRUE( pool.getRestBuffer()._buffer != oldRest );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀: 처음 꾸린 레스트, 더한 메시의 레스트, 동적 메시의 새 벌이 모두 제 구간에 제 정점 · 제 칸 번호로 올라간다
 * @details 정점 `kPoolFillChunkVertices` 를 넘는 메시는 채우기 구간 둘로 나뉜다. 변이: 구간의 첫 정점 · 메시 구간의 시작을 빠뜨리거나, 앞 갱신이 쌓은 구간을 버리지 않으면 어긋난다.
 *          동적 메시 둘은 갱신 한 번에 올라간다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, MorphRestsLandInTheirOwnSpans )
{
    ContentRecordingRHIDevice device;
    const RHIUploadPhase      phase             = RHIUploadPhaseTestAccess::open( device );
    const uint32              arrVertexCount[3] = { kPoolFillChunkVertices + 902u, 6u, 9u }; // 삼각형 목록이라 3 의 배수다
    float32                   nextValue         = 1.0f;
    const auto                makeVertices      = [&nextValue]( uint32 vertexCount )
    {
        vector<MeshVertex> listVertex( vertexCount );
        for ( MeshVertex& vertex : listVertex )
        {
            vertex._arrPosition[0] = nextValue;
            nextValue += 1.0f;
        }
        return listVertex;
    };
    GPUDeformPool            pool;
    vector<shared_ptr<Mesh>> listOwned;
    const auto               expectRests = [&]()
    {
        for ( const shared_ptr<Mesh>& mesh : listOwned )
        {
            const vector<MeshVertex>& listVertex = mesh->getDynamicVertices()->_listVertex;
            const uint32              base       = pool.getBaseOf( mesh.get() );
            const RHIBufferHandle     buffer     = pool.getRestBuffer()._buffer;
            SW_REQUIRE_TRUE( base != kInvalidPoolBase );
            SW_REQUIRE_TRUE( device.getContentBytes( buffer ) >= ( base + listVertex.size() ) * sizeof( GPUMorphVertex ) );
            const float32 slotTag = device.read<GPUMorphVertex>( buffer, static_cast<size_t>( base ) * sizeof( GPUMorphVertex ) )._normal._w;
            SW_EXPECT_TRUE( slotTag >= 1.0f );
            for ( size_t index = 0; index < listVertex.size(); ++index )
            {
                const GPUMorphVertex rest = device.read<GPUMorphVertex>( buffer, ( base + index ) * sizeof( GPUMorphVertex ) );
                SW_EXPECT_EQUAL( listVertex[index]._arrPosition[0], rest._position._x );
                SW_EXPECT_EQUAL( slotTag, rest._normal._w );
            }
        }
    };

    // 첫 메시는 다시 꾸리기로, 나머지는 빈 구간에 더하기로 들어간다.
    for ( const uint32 vertexCount : arrVertexCount )
    {
        listOwned.push_back( Mesh::create( MeshCPUAccess::Keep ) );
        SW_REQUIRE_TRUE( listOwned.back()->setDynamicVertices( makeVertices( vertexCount ) ) );
        Util::updateMorphOnly( pool, phase, Util::toPointers( listOwned ) );
        expectRests();
    }

    vector<GPUDynamicMesh> listDynamic;
    for ( const shared_ptr<Mesh>& mesh : listOwned )
    {
        SW_REQUIRE_TRUE( mesh->setDynamicVertices( makeVertices( mesh->getVertexCount() ) ) );
        listDynamic.push_back( GPUDynamicMesh{ mesh.get(), mesh->getDynamicVertices() } );
    }
    const uint32 updatesBefore = device._bufferUpdateCount;
    pool.uploadDynamicVertices( device, listDynamic );
    SW_EXPECT_EQUAL( updatesBefore + 1u, device._bufferUpdateCount );
    expectRests();
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀: 위치만 받은 동적 메시(천)는 원천 위치만 한 번에 올라가고, 컴퓨트와 같은 식으로 편 정점이 CPU 가 편 정점(`Mesh::CPUView::getCurrentVertices`)과 같다. 레스트(UV)는 첫 기하 그대로다
 * @details 변이: 구간 시작을 메시마다 옮기지 않거나, 뒷면 정점의 원천 번호 · 행렬의 열을 틀리게 실으면 위치가 어긋난다. 정점을 통째로 올리면 올린 바이트가 원천 수보다 커진다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, DynamicPositionsExpandToTheCPUVertices )
{
    using PositionMath = shadermath::DynamicPositionMath;
    ContentRecordingRHIDevice device;
    const RHIUploadPhase      phase              = RHIUploadPhaseTestAccess::open( device );
    constexpr uint32          arrSourceCount[3]  = { 3u, 300u, 6u };
    GPUDeformPool             pool;
    vector<shared_ptr<Mesh>>  listOwned;
    vector<GPUDynamicMesh>    listDynamic;
    uint32                    expectedElementCount = 0;
    for ( const uint32 sourceCount : arrSourceCount )
    {
        const shared_ptr<Mesh> mesh = Util::makeClothMesh( sourceCount );
        listOwned.push_back( mesh );
        listDynamic.push_back( GPUDynamicMesh{ mesh.get(), mesh->getDynamicVertices() } );
        expectedElementCount += shaderslot::kDynamicPositionHeaderFloat4 + sourceCount;
    }
    Util::updateMorphOnly( pool, phase, Util::toPointers( listOwned ) );
    pool.updateDeformPrograms( phase );
    const uint64 bytesBefore   = device._bufferUpdateBytes;
    const uint32 updatesBefore = device._bufferUpdateCount;
    pool.uploadDynamicVertices( device, listDynamic );
    SW_EXPECT_EQUAL( updatesBefore + 1u, device._bufferUpdateCount );
    SW_EXPECT_EQUAL( static_cast<uint64>( expectedElementCount ) * sizeof( float4 ), device._bufferUpdateBytes - bytesBefore );

    const RHIBufferHandle restBuffer     = pool.getRestBuffer()._buffer;
    const RHIBufferHandle programBuffer  = pool.getDeformProgramBuffer()._buffer;
    const RHIBufferHandle positionBuffer = pool.getDynamicPositionBuffer()._buffer;
    const auto            readPosition   = [&]( uint32 element ) { return device.read<float4>( positionBuffer, static_cast<size_t>( element ) * sizeof( float4 ) ); };
    uint32                mismatchCount  = 0;
    vector<MeshVertex>    listScratch;
    for ( const shared_ptr<Mesh>& mesh : listOwned )
    {
        const uint32 base = pool.getBaseOf( mesh.get() );
        SW_REQUIRE_TRUE( base != kInvalidPoolBase );
        // mesh_morph.hlsl 의 loadDynamicPosition 과 같은 차례로 읽는다.
        const uint32              slot        = static_cast<uint32>( device.read<GPUMorphVertex>( restBuffer, static_cast<size_t>( base ) * sizeof( GPUMorphVertex ) )._normal._w ) - 1u;
        const uint32              start       = static_cast<uint32>( device.read<float4>( programBuffer, static_cast<size_t>( slot ) * sizeof( float4 ) )._w );
        const float4              arrAxis[3]  = { readPosition( start ), readPosition( start + 1u ), readPosition( start + 2u ) };
        const uint32              sourceCount = static_cast<uint32>( readPosition( start + 3u )._x );
        const vector<MeshVertex>& listCurrent = mesh->getCPUView().getCurrentVertices( listScratch );
        for ( uint32 index = 0; index < static_cast<uint32>( listCurrent.size() ); ++index )
        {
            const float4 source = readPosition( start + shaderslot::kDynamicPositionHeaderFloat4 + PositionMath::computeSourceIndex( index, sourceCount ) );
            bool         bSame  = true;
            for ( uint32 axis = 0; axis < 3u; ++axis )
            {
                const float4& column   = arrAxis[axis];
                const float32 expanded = PositionMath::transformAxis( source._x, source._y, source._z, column._x, column._y, column._z, column._w );
                bSame                  = bSame && MathUtil::abs( expanded - listCurrent[index]._arrPosition[axis] ) <= MathUtil::kCoarseEpsilon;
            }
            const GPUMorphVertex rest = device.read<GPUMorphVertex>( restBuffer, static_cast<size_t>( base + index ) * sizeof( GPUMorphVertex ) );
            bSame                     = bSame && rest._position._w == static_cast<float32>( index );
            mismatchCount += bSame ? 0u : 1u;
        }
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀: 천 하나를 같은 격자의 새 천으로 바꾸면 새 천의 레스트 · 칸 하나 · 새 천의 위치만 올리고, 남은 천의 위치 구간은 그대로다
 * @details 프로그램 표(이웃 삼각형 표)는 격자마다 한 벌이라 새 천이 그대로 쓴다. 변이: 집합이 바뀔 때 표를 다시 짓거나 올린 벌의 기록을 통째로 비우면 바이트가 는다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, ReplacingOneClothUploadsOnlyThatCloth )
{
    constexpr uint32          kSourceCount = 48u; // 정점이 삼각형 목록이라 3 의 배수다
    constexpr uint32          kClothCount  = 4u;
    ContentRecordingRHIDevice device;
    const RHIUploadPhase      phase = RHIUploadPhaseTestAccess::open( device );
    GPUDeformPool             pool;
    vector<shared_ptr<Mesh>>  listOwned;
    for ( uint32 index = 0; index < kClothCount; ++index )
    {
        listOwned.push_back( Util::makeClothMesh( kSourceCount ) );
    }
    Util::updateCloths( pool, phase, listOwned );
    const RHIBufferHandle programBuffer  = pool.getDeformProgramBuffer()._buffer;
    const RHIBufferHandle positionBuffer = pool.getDynamicPositionBuffer()._buffer;
    const auto            readHead       = [&]( const Mesh& mesh )
    {
        const size_t  base    = pool.getBaseOf( &mesh );
        const float32 slotTag = device.read<GPUMorphVertex>( pool.getRestBuffer()._buffer, base * sizeof( GPUMorphVertex ) )._normal._w;
        return device.read<float4>( programBuffer, ( static_cast<size_t>( slotTag ) - 1u ) * sizeof( float4 ) );
    };
    const float4 keptHead = readHead( *listOwned[1] );

    uint64 bytesBefore = device._bufferUpdateBytes;
    Util::updateCloths( pool, phase, listOwned );
    SW_EXPECT_EQUAL( bytesBefore, device._bufferUpdateBytes );

    listOwned[0] = Util::makeClothMesh( kSourceCount );
    bytesBefore  = device._bufferUpdateBytes;
    Util::updateCloths( pool, phase, listOwned );
    const uint64 restBytes     = uint64{ listOwned[0]->getVertexCount() + shaderslot::kDynamicPositionHeaderFloat4 } * sizeof( GPUMorphVertex );
    const uint64 positionBytes = uint64{ shaderslot::kDynamicPositionHeaderFloat4 + kSourceCount } * sizeof( float4 );
    SW_EXPECT_EQUAL( restBytes + sizeof( float4 ) + positionBytes, device._bufferUpdateBytes - bytesBefore );
    SW_EXPECT_EQUAL( programBuffer, pool.getDeformProgramBuffer()._buffer );
    SW_EXPECT_EQUAL( positionBuffer, pool.getDynamicPositionBuffer()._buffer );

    // 새 천의 칸은 같은 이웃 표와 제 구간을 가리키고, 남은 천의 칸은 그대로다.
    const float4 newHead = readHead( *listOwned[0] );
    SW_EXPECT_EQUAL( keptHead._x, newHead._x );
    SW_EXPECT_EQUAL( static_cast<float32>( pool.getBaseOf( listOwned[0].get() ) ), newHead._w );
    SW_EXPECT_EQUAL( keptHead._w, readHead( *listOwned[1] )._w );
    const float4 positionCount = device.read<float4>( positionBuffer, ( static_cast<size_t>( newHead._w ) + 3u ) * sizeof( float4 ) );
    SW_EXPECT_EQUAL( static_cast<float32>( kSourceCount ), positionCount._x );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 스킨 결과: 캐릭터가 들고 나거나 LOD 가 바뀐 프레임에도 남은 칸은 지난 프레임의 결과 자리를 안다. 새 주인 · 새 단계의 칸만 기록이 없다
 * @details 정점 64 개(낮은 단계 32 개)인 칸 셋에서 0 번이 나가고 같은 번호를 새 세대가 받으며 2 번은 단계가 바뀐다. 1 번은 자리가 64 → 0 으로 옮겨진다.
 *          변이: 배치가 바뀔 때 벌의 기록을 버리면 지난 이동이 무효이고, 지난 시작을 이번 시작으로 실으면 1 번이 남의 결과를 지난 위치로 읽는다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinHistorySurvivesOtherSlotsChanging )
{
    constexpr uint32          kSkinVertexCount  = 64u;
    constexpr uint32          kLowerVertexCount = 32u;
    ContentRecordingRHIDevice device;
    const RHIUploadPhase      phase = RHIUploadPhaseTestAccess::open( device );
    const shared_ptr<Mesh>    mesh  = SkinFillTestUtil::makeSkinMesh( 1u, kSkinVertexCount, kLowerVertexCount, 0u );
    Util::createProxies( device, vector<Mesh*>{ mesh.get() } );
    GPUDeformPool pool;
    const auto    drawFrame = [&]( const vector<AnimationSkinAllocationKey>& listSlot, const vector<uint32>& listLOD )
    {
        pool.update( phase, vector<Mesh*>{}, vector<Mesh*>( listSlot.size(), mesh.get() ), listSlot, listLOD, vector<uint8>( listSlot.size(), SW_FALSE ), Util::kMaxPoolVertices );
        pool.advanceSkinHistory();
        pool.markSkinDispatched();
    };
    const auto readOffset = [&]( uint32 slot )
    { return device.read<GPUSkinResultOffset>( pool.getSkinResultOffsetBuffer()._buffer, static_cast<size_t>( slot ) * sizeof( GPUSkinResultOffset ) ); };

    vector<AnimationSkinAllocationKey> listSlot{ AnimationSkinAllocationKey{ 0u, 0u }, AnimationSkinAllocationKey{ 1u, 0u }, AnimationSkinAllocationKey{ 2u, 0u } };
    vector<uint32>                     listLOD{ 0u, 0u, 0u };
    drawFrame( listSlot, listLOD );
    SW_EXPECT_EQUAL( kInvalidPoolBase, readOffset( 1u )._previousStart );

    // 배치를 놓은 다음 프레임에 지난 시작을 한 번 맞추고, 그 뒤에는 아무것도 올리지 않는다.
    drawFrame( listSlot, listLOD );
    SW_EXPECT_EQUAL( kSkinVertexCount, readOffset( 1u )._resultStart );
    SW_EXPECT_EQUAL( kSkinVertexCount, readOffset( 1u )._previousStart );
    SW_EXPECT_TRUE( pool.getSkinPreviousShift() != kInvalidPoolBase );
    const uint64 bytesBefore = device._bufferUpdateBytes;
    drawFrame( listSlot, listLOD );
    SW_EXPECT_EQUAL( bytesBefore, device._bufferUpdateBytes );

    listSlot = { AnimationSkinAllocationKey{ 1u, 0u }, AnimationSkinAllocationKey{ 2u, 0u }, AnimationSkinAllocationKey{ 0u, 1u } };
    listLOD  = { 0u, 1u, 0u };
    drawFrame( listSlot, listLOD );
    SW_EXPECT_TRUE( pool.getSkinPreviousShift() != kInvalidPoolBase );
    SW_EXPECT_EQUAL( 0u, readOffset( 1u )._resultStart );
    SW_EXPECT_EQUAL( kSkinVertexCount, readOffset( 1u )._previousStart );
    SW_EXPECT_EQUAL( kInvalidPoolBase, readOffset( 2u )._previousStart );
    SW_EXPECT_EQUAL( kInvalidPoolBase, readOffset( 0u )._previousStart );

    // 벌이 자라면 모두의 자리가 옮겨진다 — 그 프레임만 기록이 없다.
    listSlot.push_back( AnimationSkinAllocationKey{ 3u, 0u } );
    listSlot.push_back( AnimationSkinAllocationKey{ 4u, 0u } );
    listLOD.push_back( 0u );
    listLOD.push_back( 0u );
    drawFrame( listSlot, listLOD );
    SW_EXPECT_EQUAL( kInvalidPoolBase, pool.getSkinPreviousShift() );
    drawFrame( listSlot, listLOD );
    SW_EXPECT_TRUE( pool.getSkinPreviousShift() != kInvalidPoolBase );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀: 장치가 업로드를 거절(`Rejected`)하면 같은 목록으로는 다시 꾸리지 않고, 장치를 놓은 뒤에 다시 올린다
 * @details 거절은 다시 내도 거절된다(`RHISubmitResult`). 다시 꾸리면 프레임마다 버퍼를 새로 만든다. 다시 꾸리는 것은 `Busy` 뿐이다(`RHIRejectedRequestCache`).
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, MorphPoolDoesNotRetryRejectedUpload )
{
    test::FakeRHIDevice  device;
    const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );

    const vector<shared_ptr<Mesh>> listOwned = Util::makeMeshes( 1 );
    const vector<Mesh*>            listMesh  = Util::toPointers( listOwned );
    GPUDeformPool               pool;
    SW_EXPECT_LOG( "GPUDeformPool.UploadRejected" );
    device._bufferUpdateResult = RHISubmitResult::Rejected;
    Util::updateMorphOnly( pool, phase, listMesh );
    SW_EXPECT_EQUAL( uint64{ 0 }, device._bufferUpdateBytes );

    device._bufferUpdateResult = RHISubmitResult::Accepted;
    Util::updateMorphOnly( pool, phase, listMesh );
    SW_EXPECT_EQUAL( uint64{ 0 }, device._bufferUpdateBytes );

    pool.release( &device );
    Util::updateMorphOnly( pool, phase, listMesh );
    SW_EXPECT_TRUE( device._bufferUpdateBytes > 0u );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 정점 애니메이션 풀: 테이블 A → B 교체(다시 둠), C 더하기(구간만), 같은 목록(아무것도 안 함)
 * @details 테이블 W 단어(프레임 400, 19210 단어)의 첫 용량은 W × 1.5 다(최소 16384 보다 크다). A 를 B 로 바꾸면 A 구간이 펜스를 기다려 남은 자리가 W 보다 작아 새 버퍼로 다시 둔다.
 *          C(프레임 100, 4810 단어)는 남은 자리 W / 2 에 든다. 바이트는 둔 테이블마다 한 번(단어 × 4)이다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, VertexAnimationPoolUploadBytesAndRepacks )
{
    test::FakeRHIDevice    device;
    const RHIUploadPhase   phase = RHIUploadPhaseTestAccess::open( device );
    const shared_ptr<Mesh> meshA = test::MeshTestShapes::makeAnimatedCube( 400 );
    const shared_ptr<Mesh> meshB = test::MeshTestShapes::makeAnimatedCube( 400 );
    const shared_ptr<Mesh> meshC = test::MeshTestShapes::makeAnimatedCube( 100 );
    SW_REQUIRE_NOT_NULL( meshA.get() );
    SW_REQUIRE_NOT_NULL( meshB.get() );
    SW_REQUIRE_NOT_NULL( meshC.get() );

    GPUVertexAnimationPool pool;
    uint32                 repackCount = 0;
    RHIBufferHandle        lastBuffer{ 0 };
    const auto             rebuild = [&]( const vector<Mesh*>& listMesh )
    {
        pool.rebuild( phase, listMesh );
        if ( pool.getBuffer()._buffer != lastBuffer )
            ++repackCount;
        lastBuffer = pool.getBuffer()._buffer;
    };

    rebuild( vector<Mesh*>{ meshA.get() } );
    rebuild( vector<Mesh*>{ meshB.get() } );
    rebuild( vector<Mesh*>{ meshB.get(), meshC.get() } );
    rebuild( vector<Mesh*>{ meshB.get(), meshC.get() } );
    SW_EXPECT_EQUAL( 2u, repackCount );
    SW_EXPECT_TRUE( pool.getBaseOf( meshC.get() ) != kInvalidPoolBase );
    const uint64 words = Util::getTableWords( *meshA ) + Util::getTableWords( *meshB ) + Util::getTableWords( *meshC );
    SW_EXPECT_EQUAL( words * uint64{ sizeof( uint32 ) }, device._bufferUpdateBytes );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 정점 애니메이션 풀: 테이블 업로드가 `Busy` 면 같은 목록의 다음 rebuild 가 다시 꾸려 올린다
 * @details 미룬 표시가 없으면 목록이 같은 rebuild 는 아무것도 하지 않아 테이블이 빈 채로 남는다(`RHIRejectedRequestCache::consumeRetry`).
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, VertexAnimationPoolRetriesBusyUpload )
{
    test::FakeRHIDevice    device;
    const RHIUploadPhase   phase = RHIUploadPhaseTestAccess::open( device );
    const shared_ptr<Mesh> mesh  = test::MeshTestShapes::makeAnimatedCube( 100 );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    const vector<Mesh*> listMesh = { mesh.get() };

    GPUVertexAnimationPool pool;
    device._bufferUpdateResult = RHISubmitResult::Busy;
    pool.rebuild( phase, listMesh );
    SW_EXPECT_EQUAL( uint64{ 0 }, device._bufferUpdateBytes );

    device._bufferUpdateResult = RHISubmitResult::Accepted;
    pool.rebuild( phase, listMesh );
    SW_EXPECT_EQUAL( Util::getTableWords( *mesh ) * uint64{ sizeof( uint32 ) }, device._bufferUpdateBytes );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 스킨드 메시 0 → 150(한 프레임에 하나씩, 칸마다 하나)에서 올린 바이트와 다시 꾸린 횟수
 * @details 메시 하나는 정점 64 · 본 2(LOD · 모프 없음)라 레스트 할당기에서 66, 가중치 할당기에서 64 를 받는다. 최소 4096 에서 1.5 배씩 자라
 *          메시 1(버퍼 없음) · 63 · 95 · 143 번째에 다시 꾸린다(넷, 레스트가 먼저 찬다). 원본은 프록시나 옛 버퍼에서 GPU 복사라 풀이 올리는 바이트가 없다. 변이: 원본을 CPU 에서 채우면 바이트가 는다.
 *          프레임마다 인스턴스 표(인스턴스당 48 B)와 칸 표(칸당 16 B)를 통째로 올린다. 같은 목록의 다음 프레임은 아무것도 올리지 않는다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinSourceUploadBytesAndRepacks )
{
    test::FakeRHIDevice      device;
    const RHIUploadPhase     phase       = RHIUploadPhaseTestAccess::open( device );
    constexpr uint32         kMeshCount  = 150u;
    const uint64             rowBytes    = uint64{ sizeof( GPUSkinInstanceRow ) } + uint64{ sizeof( GPUSkinResultOffset ) };
    const vector<Mesh*>      listNoMorph = {};
    vector<shared_ptr<Mesh>> listOwned   = Util::makeMeshes( kMeshCount );
    for ( const shared_ptr<Mesh>& mesh : listOwned )
    {
        SW_REQUIRE_TRUE( mesh->setSkin( vector<MeshSkinVertex>( Util::kVertexCount ), MeshSkinBinding::makeIdentity( 2u ) ) );
        SW_REQUIRE_TRUE( mesh->hasSkin() );
    }
    Util::createProxies( device, Util::toPointers( listOwned ) );

    vector<Mesh*>                listMesh;
    vector<AnimationSkinAllocationKey> listSlot;
    vector<uint32>               listLOD;
    GPUDeformPool             pool;
    uint32                       repackCount = 0;
    RHIBufferHandle              lastBuffer{ 0 };
    for ( uint32 index = 0; index < kMeshCount; ++index )
    {
        listMesh.push_back( listOwned[index].get() );
        listSlot.push_back( AnimationSkinAllocationKey{ index, 0u } );
        listLOD.push_back( kInvalidPoolBase );
        pool.update( phase, listNoMorph, listMesh, listSlot, listLOD, vector<uint8>( listMesh.size(), SW_FALSE ), Util::kMaxPoolVertices );
        if ( pool.getSkinRestBuffer()._buffer != lastBuffer )
            ++repackCount;
        lastBuffer = pool.getSkinRestBuffer()._buffer;
    }
    SW_EXPECT_EQUAL( 4u, repackCount );
    SW_EXPECT_EQUAL( kMeshCount * Util::kVertexCount, pool.getSkinSourceVertexCount() );
    SW_EXPECT_EQUAL( kMeshCount, pool.getSkinInstanceCount() );
    // 표: 프레임 k 에 k 줄.
    const uint64 rowUploads = uint64{ kMeshCount } * ( kMeshCount + 1u ) / 2u;
    // 표 뒤의 묶음 → 인스턴스 표(uint4 단위).
    uint64 tableBytes = 0;
    for ( uint32 rowCount = 1; rowCount <= kMeshCount; ++rowCount )
    {
        const uint32 groupCount = ( rowCount * Util::kVertexCount + shaderslot::kSkinVerticesPerGroup - 1u ) / shaderslot::kSkinVerticesPerGroup;
        tableBytes += uint64{ ( groupCount + 3u ) / 4u } * sizeof( float4 );
    }
    SW_EXPECT_EQUAL( rowUploads * rowBytes + tableBytes, device._bufferUpdateBytes );

    const uint64 bytesBefore = device._bufferUpdateBytes;
    pool.update( phase, listNoMorph, listMesh, listSlot, listLOD, vector<uint8>( listMesh.size(), SW_FALSE ), Util::kMaxPoolVertices );
    SW_EXPECT_EQUAL( bytesBefore, device._bufferUpdateBytes );
    SW_EXPECT_EQUAL( lastBuffer, pool.getSkinRestBuffer()._buffer );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 자라며 옛 버퍼에서 GPU 복사로 옮긴 내용은 새 풀에 처음부터 넣은 내용과 바이트까지 같고, 풀은 원본을 CPU 에서 올리지 않는다
 * @details 가중치 할당기가 최소 4096 에서 1.5 배씩 자라 갱신마다 다시 꾸린다(3000 → 4500, +2500 → 8250, +6000 → 17250, +12000).
 *          뒤의 두 갱신은 복사를 기록하지 않고 잇따라 일어난다(그리지 않는 프레임). 쌓인 순서대로 기록해야 둘째 버퍼를 거친 내용이 맞다.
 *          변이: 복사를 거꾸로 기록하거나, 다시 꾸릴 때 쌓인 복사를 버리거나, 차이 구간의 복사를 빠뜨리면 바이트 비교가 진다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinSourceRepackCopiesMatchFreshUpload )
{
    GrowingSkinPool          growing;
    vector<shared_ptr<Mesh>> listOwned{ SkinFillTestUtil::makeSkinMesh( 1u, 3000u, 0u, 3u ) };
    growing.update( listOwned );
    SW_EXPECT_EQUAL( size_t{ 3 }, growing.recordCopies() ); // 프록시의 레스트 · 역 바인드와 차이 · 가중치
    const RHIBufferHandle firstRest = growing._pool.getSkinRestBuffer()._buffer;

    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 2u, 2000u, 500u, 0u ) );
    growing.update( listOwned );
    const RHIBufferHandle secondRest = growing._pool.getSkinRestBuffer()._buffer;
    SW_REQUIRE_TRUE( secondRest != firstRest );
    SW_EXPECT_EQUAL( uint64{ 0 }, growing._device.getUploadedBytes( secondRest ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, growing._device.getUploadedBytes( growing._pool.getSkinWeightBuffer()._buffer ) );
    SW_EXPECT_TRUE( growing._device._uniqueLiveBuffer.count( firstRest ) != 0 ); // 아직 기록하지 않은 복사가 읽는다
    SW_EXPECT_EQUAL( size_t{ 3 + 3 }, growing.recordCopies() );                  // 옛 버퍼에서 첫 원본 셋, 프록시에서 새 원본 셋
    SW_EXPECT_TRUE( growing._device._uniqueLiveBuffer.count( firstRest ) == 0 );
    growing.expectSameAsFreshPool( listOwned );

    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 3u, 6000u, 0u, 2u ) );
    growing.update( listOwned );
    SW_REQUIRE_TRUE( growing._pool.getSkinRestBuffer()._buffer != secondRest );
    const RHIBufferHandle thirdRest = growing._pool.getSkinRestBuffer()._buffer;
    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 4u, 12000u, 0u, 0u ) );
    growing.update( listOwned );
    SW_REQUIRE_TRUE( growing._pool.getSkinRestBuffer()._buffer != thirdRest );
    SW_EXPECT_EQUAL( size_t{ ( 6 + 3 ) + ( 9 + 3 ) }, growing.recordCopies() ); // (옛 버퍼 + 새 원본): 원본 둘 + 셋째, 이어서 셋 + 넷째. 원본마다 셋이다
    growing.expectSameAsFreshPool( listOwned );
    growing._pool.release( &growing._device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 복사를 기록하기 전에 나간 원본의 복사만 버리고, 남은 원본의 복사는 모두 남는다
 * @details 남는 것은 첫 원본 셋(옛 버퍼에서)과 셋째 원본 셋(프록시에서)이다. 변이: 나간 원본의 복사를 남기면 수가 9 가 된다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, RemovedSkinSourceDropsOnlyItsCopies )
{
    GrowingSkinPool          growing;
    vector<shared_ptr<Mesh>> listOwned{ SkinFillTestUtil::makeSkinMesh( 1u, 3000u, 0u, 3u ) };
    growing.update( listOwned );
    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 2u, 1000u, 0u, 0u ) );
    growing.update( listOwned );
    (void)growing.recordCopies();

    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 3u, 9000u, 0u, 0u ) );
    growing.update( listOwned ); // 다시 꾸린다. 기록하지 않는 프레임이다
    listOwned.erase( listOwned.begin() + 1 );
    growing.update( listOwned ); // 둘째 원본이 나간다
    SW_EXPECT_EQUAL( size_t{ 3 + 3 }, growing.recordCopies() );
    growing.expectSameAsFreshPool( listOwned );
    growing._pool.release( &growing._device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 모프 차이는 정점별로 모이고 정점 안에서는 타깃 번호 · 차이 번호 차례이며, 가중치의 셋째 원소가 그 구간(상대 시작 · 수)입니다
 * @details 정점 4 개, 타깃 둘이 정점 2 · 0 을 서로 다른 차례로 건드린다. 차이 구간은 (정점 0: 타깃 0 · 1)(정점 2: 타깃 0 · 1) 순이고 정점 1 · 3 은 수 0 이다.
 *          레스트 버퍼 안 차이 구간 시작과 가중치 버퍼 안 시작은 인스턴스 표 첫 줄(`GPUSkinInstanceRow`)에서 읽는다(구간 풀이 둔 자리에 기대지 않는다).
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinSourceGroupsMorphDeltasByVertex )
{
    ContentRecordingRHIDevice device;
    const RHIUploadPhase      phase = RHIUploadPhaseTestAccess::open( device );
    constexpr uint32          kVertexCount = 4u;
    const shared_ptr<Mesh>    mesh         = test::MeshTestShapes::makeWideMesh( kVertexCount );
    SW_REQUIRE_TRUE( mesh->setSkin( vector<MeshSkinVertex>( kVertexCount ), MeshSkinBinding::makeIdentity( 2u ) ) );
    vector<MeshMorphTarget> listTarget( 2 );
    listTarget[0]._listDelta = {
        MeshMorphTarget::Delta{2u, float3{ 1.0f, 0.0f, 0.0f }, float3{}},
        MeshMorphTarget::Delta{0u, float3{ 2.0f, 0.0f, 0.0f }, float3{}}
    };
    listTarget[1]._listDelta = {
        MeshMorphTarget::Delta{0u, float3{ 3.0f, 0.0f, 0.0f }, float3{}},
        MeshMorphTarget::Delta{2u, float3{ 4.0f, 0.0f, 0.0f }, float3{}}
    };
    SW_REQUIRE_TRUE( mesh->setMorphTargets( std::move( listTarget ) ) );
    SW_REQUIRE_TRUE( mesh->hasSkin() );

    Util::createProxies( device, vector<Mesh*>{ mesh.get() } );
    GPUDeformPool pool;
    pool.update( phase, vector<Mesh*>{}, vector<Mesh*>{ mesh.get() }, vector<AnimationSkinAllocationKey>{ AnimationSkinAllocationKey{ 0u, 0u } }, vector<uint32>{ kInvalidPoolBase },
                 vector<uint8>{ SW_FALSE }, Util::kMaxPoolVertices );
    (void)Util::applyPendingCopies( pool, device );
    const RHIBufferHandle restBuffer     = pool.getSkinRestBuffer()._buffer;
    const RHIBufferHandle weightBuffer   = pool.getSkinWeightBuffer()._buffer;
    const RHIBufferHandle instanceBuffer = pool.getSkinInstanceBuffer()._buffer;
    SW_REQUIRE_TRUE( device.getContentBytes( instanceBuffer ) >= sizeof( GPUSkinInstanceRow ) );
    const GPUSkinInstanceRow row = device.read<GPUSkinInstanceRow>( instanceBuffer, 0 );

    // 차이: (위치 x, 타깃 번호) 차례.
    const float32 arrExpectedX[4]      = { 2.0f, 3.0f, 1.0f, 4.0f };
    const float32 arrExpectedTarget[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
    SW_REQUIRE_TRUE( device.getContentBytes( restBuffer ) >= ( static_cast<size_t>( row._deltaBase ) + 4u ) * sizeof( GPUMorphVertex ) );
    for ( uint32 index = 0; index < 4u; ++index )
    {
        const GPUMorphVertex delta = device.read<GPUMorphVertex>( restBuffer, ( static_cast<size_t>( row._deltaBase ) + index ) * sizeof( GPUMorphVertex ) );
        SW_EXPECT_EQUAL( arrExpectedX[index], delta._position._x );
        SW_EXPECT_EQUAL( arrExpectedTarget[index], delta._position._w );
        SW_EXPECT_EQUAL( 0.0f, delta._tangent._x ); // 차이의 탄젠트 칸은 비어 있다
    }

    // 가중치 셋째 원소: (차이 구간 시작, 수).
    const float32 arrExpectedStart[kVertexCount] = { 0.0f, 2.0f, 2.0f, 4.0f };
    const float32 arrExpectedCount[kVertexCount] = { 2.0f, 0.0f, 2.0f, 0.0f };
    constexpr size_t kWeightStride               = shaderslot::kSkinFloat4PerVertex * sizeof( float4 );
    SW_REQUIRE_TRUE( device.getContentBytes( weightBuffer ) >= ( static_cast<size_t>( row._sourceBase ) + kVertexCount ) * kWeightStride );
    for ( uint32 vertexIndex = 0; vertexIndex < kVertexCount; ++vertexIndex )
    {
        const float4 range = device.read<float4>( weightBuffer, ( static_cast<size_t>( row._sourceBase ) + vertexIndex ) * kWeightStride + 2u * sizeof( float4 ) );
        SW_EXPECT_EQUAL( arrExpectedStart[vertexIndex], range._x );
        SW_EXPECT_EQUAL( arrExpectedCount[vertexIndex], range._y );
    }
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 한 갱신에 든 여러 원본은 제 구간에 제 차이 · 가중치를 받습니다(원본마다의 복사가 구간을 섞지 않는다)
 * @details 원본 24 개(정점 4 개)가 모두 한 프레임에 들어온다. 원본 i 는 타깃 하나가 정점 i % 4 에 차이 하나(위치 x = 10 × (i + 1))를 건다.
 *          인스턴스 표 줄 i 의 차이 시작 · 가중치 시작에서 원본 i 의 차이와 정점별 (상대 시작 · 수)를 읽는다. 원본 사이 칸이 겹치면 값이 섞인다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinSourcesFilledTogetherKeepTheirOwnRanges )
{
    ContentRecordingRHIDevice device;
    const RHIUploadPhase      phase        = RHIUploadPhaseTestAccess::open( device );
    constexpr uint32          kVertexCount = 4u;
    constexpr uint32          kSourceCount = 24u;
    vector<shared_ptr<Mesh>>  listOwned    = Util::makeMeshes( kSourceCount, kVertexCount );
    vector<Mesh*>             listMesh;
    vector<AnimationSkinAllocationKey> listSlot;
    vector<uint32>               listLOD;
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        Mesh& mesh = *listOwned[index];
        SW_REQUIRE_TRUE( mesh.setSkin( vector<MeshSkinVertex>( kVertexCount ), MeshSkinBinding::makeIdentity( 2u ) ) );
        vector<MeshMorphTarget> listTarget( 1 );
        listTarget[0]._listDelta = {
            MeshMorphTarget::Delta{ index % kVertexCount, float3{ 10.0f * static_cast<float32>( index + 1u ), 0.0f, 0.0f }, float3{} }
        };
        SW_REQUIRE_TRUE( mesh.setMorphTargets( std::move( listTarget ) ) );
        listMesh.push_back( &mesh );
        listSlot.push_back( AnimationSkinAllocationKey{ index, 0u } );
        listLOD.push_back( kInvalidPoolBase );
    }

    Util::createProxies( device, listMesh );
    GPUDeformPool pool;
    pool.update( phase, vector<Mesh*>{}, listMesh, listSlot, listLOD, vector<uint8>( listMesh.size(), SW_FALSE ), Util::kMaxPoolVertices );
    (void)Util::applyPendingCopies( pool, device );
    const RHIBufferHandle restBuffer     = pool.getSkinRestBuffer()._buffer;
    const RHIBufferHandle weightBuffer   = pool.getSkinWeightBuffer()._buffer;
    const RHIBufferHandle instanceBuffer = pool.getSkinInstanceBuffer()._buffer;
    SW_REQUIRE_TRUE( device.getContentBytes( instanceBuffer ) >= kSourceCount * sizeof( GPUSkinInstanceRow ) );
    constexpr size_t kWeightStride = shaderslot::kSkinFloat4PerVertex * sizeof( float4 );
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        const GPUSkinInstanceRow row = device.read<GPUSkinInstanceRow>( instanceBuffer, index * sizeof( GPUSkinInstanceRow ) );
        SW_REQUIRE_TRUE( device.getContentBytes( restBuffer ) >= ( static_cast<size_t>( row._deltaBase ) + 1u ) * sizeof( GPUMorphVertex ) );
        const GPUMorphVertex delta = device.read<GPUMorphVertex>( restBuffer, static_cast<size_t>( row._deltaBase ) * sizeof( GPUMorphVertex ) );
        SW_EXPECT_EQUAL( 10.0f * static_cast<float32>( index + 1u ), delta._position._x );
        SW_REQUIRE_TRUE( device.getContentBytes( weightBuffer ) >= ( static_cast<size_t>( row._sourceBase ) + kVertexCount ) * kWeightStride );
        const uint32 deltaVertex = index % kVertexCount;
        for ( uint32 vertexIndex = 0; vertexIndex < kVertexCount; ++vertexIndex )
        {
            const float4 range = device.read<float4>( weightBuffer, ( static_cast<size_t>( row._sourceBase ) + vertexIndex ) * kWeightStride + 2u * sizeof( float4 ) );
            SW_EXPECT_EQUAL( vertexIndex > deltaVertex ? 1.0f : 0.0f, range._x );
            SW_EXPECT_EQUAL( vertexIndex == deltaVertex ? 1.0f : 0.0f, range._y );
        }
    }
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 정점이 많은 원본 하나도 정점별 값 · 차이 모음이 직렬로 센 값과 같습니다
 * @details 정점 20000 · 타깃 셋의 원본이다. 타깃마다 정점을 다른 방향으로 훑어도 차이는 정점별로 모인다(정점 안은 타깃 · 차이 차례).
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinSourceHugeSourceMatchesMesh )
{
    vector<shared_ptr<Mesh>> listOwned;
    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 1u, 20000u, 0u, 3u ) );
    SkinFillTestUtil::expectFilledTogether( listOwned );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 작은 원본 여럿 사이에 낀 거대 원본(모프 · 낮은 단계)도 한 갱신에서 제 구간 값을 지킵니다
 * @details 작은 원본 20 개(정점 50, 짝수 번째만 모프 타깃 둘), 낮은 단계 정점 20 개가 붙은 정점 4090 짜리(그릴 정점 4110 개), 모프 정점 9000 짜리가 섞인다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinSourceSmallAndHugeSourcesTogetherMatchMesh )
{
    vector<shared_ptr<Mesh>> listOwned;
    for ( uint32 index = 0; index < 10u; ++index )
    {
        listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 10u + index, 50u, 0u, index % 2u == 0u ? 2u : 0u ) );
    }
    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 2u, 4090u, 20u, 0u ) );
    for ( uint32 index = 10; index < 20u; ++index )
    {
        listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 10u + index, 50u, 0u, index % 2u == 0u ? 2u : 0u ) );
    }
    listOwned.push_back( SkinFillTestUtil::makeSkinMesh( 3u, 9000u, 0u, 2u ) );
    SkinFillTestUtil::expectFilledTogether( listOwned );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 원본: 렌더 프록시가 없는 메시는 알리고 그리지 않으며, 프록시가 생기면 같은 목록의 다음 갱신이 넣는다
 * @details 변이: 못 넣은 표시(`isMissingSourceReady`)를 보지 않으면 목록이 같은 둘째 갱신이 일찍 끝나 원본이 0 으로 남는다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinSourceWaitsForTheRenderProxy )
{
    SW_EXPECT_LOG( "GPUDeformPool.SkinSourceNotCreated" );
    ContentRecordingRHIDevice                device;
    const RHIUploadPhase                     phase     = RHIUploadPhaseTestAccess::open( device );
    const vector<shared_ptr<Mesh>>           listOwned = { SkinFillTestUtil::makeSkinMesh( 1u, 50u, 0u, 2u ) };
    const vector<Mesh*>                      listMesh  = Util::toPointers( listOwned );
    const vector<AnimationSkinAllocationKey> listSlot  = { AnimationSkinAllocationKey{ 0u, 0u } };
    GPUDeformPool                            pool;
    const auto                               update = [&]()
    { pool.update( phase, vector<Mesh*>{}, listMesh, listSlot, vector<uint32>{ kInvalidPoolBase }, vector<uint8>{ SW_FALSE }, Util::kMaxPoolVertices ); };

    update();
    SW_EXPECT_EQUAL( 0u, pool.getSkinSourceVertexCount() );
    SW_EXPECT_EQUAL( 0u, pool.getSkinInstanceCount() );

    Util::createProxies( device, listMesh );
    update();
    SW_EXPECT_EQUAL( 50u, pool.getSkinSourceVertexCount() );
    SW_EXPECT_EQUAL( 1u, pool.getSkinInstanceCount() );
    SW_EXPECT_EQUAL( size_t{ 3 }, Util::applyPendingCopies( pool, device ) );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 묶음 → 인스턴스 표의 낱말은 묶음 첫 정점이 속한 줄이고, 거기서 앞으로만 찾으면 모든 정점의 줄이 나온다(mesh_skin.hlsl 의 `findInstance`)
 * @details 묶음(64 정점)보다 작은 인스턴스 여럿과, 묶음 중간 · 경계에서 시작하는 인스턴스를 섞는다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinInstanceTableFindsTheRowOfEveryVertex )
{
    const uint32               arrVertexCount[] = { 3u, 5u, 100u, 20u, 64u, 1u, 200u, 7u };
    vector<GPUSkinInstanceRow> listRow;
    uint32                     vertexCount = 0;
    for ( const uint32 count : arrVertexCount )
    {
        GPUSkinInstanceRow row{};
        row._resultOffset = vertexCount;
        row._vertexCount  = count;
        listRow.push_back( row );
        vertexCount += count;
    }
    vector<uint32> listWord;
    GPUSkinInstanceRow::populateInstanceBuffer( listRow, vertexCount, listWord );

    const size_t rowWordCount = listRow.size() * ( sizeof( GPUSkinInstanceRow ) / sizeof( uint32 ) );
    const uint32 groupCount   = ( vertexCount + shaderslot::kSkinVerticesPerGroup - 1u ) / shaderslot::kSkinVerticesPerGroup;
    SW_REQUIRE_TRUE( listWord.size() >= rowWordCount + groupCount );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listWord.size() % 4u ) );
    SW_EXPECT_EQUAL( listRow[1]._resultOffset, listWord[sizeof( GPUSkinInstanceRow ) / sizeof( uint32 )] );
    for ( uint32 vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
    {
        uint32 instance = listWord[rowWordCount + vertexIndex / shaderslot::kSkinVerticesPerGroup];
        while ( instance + 1u < listRow.size() && listRow[instance + 1u]._resultOffset <= vertexIndex )
        {
            ++instance;
        }
        SW_REQUIRE_TRUE( listRow[instance]._resultOffset <= vertexIndex );
        SW_REQUIRE_TRUE( vertexIndex < listRow[instance]._resultOffset + listRow[instance]._vertexCount );
    }

    GPUSkinInstanceRow::populateInstanceBuffer( {}, 0u, listWord );
    SW_EXPECT_TRUE( listWord.empty() );
}

/**
 * @brief [GPUSpanPoolUploadTest] 인스턴스의 포즈 쓰기는 지난 값 위에서도 제 본 행 · 프레임 값을 모두 쓰고(없는 본은 바인드 자세, 없는 모프 가중치는 0) 이웃 인스턴스의 자리는 건드리지 않는다
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinPoseWriteLeavesNoStaleValue )
{
    // 역 바인드의 이동 x 가 본마다 다르다. 없는 본의 행은 그 역(이동 부호가 뒤집힌다)이라, 역을 빼먹거나 다른 본의 것을 쓰면 진다.
    vector<float4x4> listInverseBind( 2u, float4x4::Identity );
    listInverseBind[0]._41 = -4.0f;
    listInverseBind[1]._41 = -5.0f;
    const vector<float4x4> listSingleInverseBind{ listInverseBind[0] };
    constexpr float32    kStale = 7.0f;
    const vector<float4> listBoneRow{ float4{ 9.0f, 9.0f, 9.0f, 9.0f }, float4{ 2.0f, 0.0f, 0.0f, 1.0f }, float4{ 0.0f, 2.0f, 0.0f, 2.0f }, float4{ 0.0f, 0.0f, 2.0f, 3.0f } };
    const vector<float32> listMorphWeight{ 0.25f, 0.5f };
    // 본 float4 아홉(A 본 둘 + B 본 하나) 뒤에 프레임 값: A = float 36 ~ 38(방식 + 타깃 둘), B = 39 ~ 40(방식 + 타깃 하나). 한 float4 를 둘이 나눠 쓴다.
    vector<float4> listPose( 11u, float4{ kStale, kStale, kStale, kStale } );
    GPUSkinInstanceRow rowA{};
    rowA._paletteBase      = 0u;
    rowA._frameValueBase   = 36u;
    rowA._morphTargetCount = 2u;
    GPUSkinInstanceRow rowB{};
    rowB._paletteBase      = 2u;
    rowB._frameValueBase   = 39u;
    rowB._morphTargetCount = 1u;
    GPUSkinPalette entry{};
    entry._firstRow         = 1u;
    entry._boneCount        = 1u; // 메시의 본 둘 가운데 하나만 있다
    entry._firstMorphWeight = 1u;
    entry._morphWeightCount = 2u; // 목록이 한 개뿐이다
    const auto expectBindRow = [&]( uint32 boneRow, float32 expectedX )
    {
        SW_EXPECT_NEAR( 1.0f, listPose[boneRow]._x, 1.0e-5f );
        SW_EXPECT_NEAR( 0.0f, listPose[boneRow]._y, 1.0e-5f );
        SW_EXPECT_NEAR( expectedX, listPose[boneRow]._w, 1.0e-5f );
        SW_EXPECT_NEAR( 1.0f, listPose[boneRow + 1u]._y, 1.0e-5f );
        SW_EXPECT_NEAR( 1.0f, listPose[boneRow + 2u]._z, 1.0e-5f );
    };
    rowA.writePose( listPose.data(), listInverseBind, &entry, &listBoneRow, &listMorphWeight );
    rowB.writePose( listPose.data(), listSingleInverseBind, nullptr, &listBoneRow, &listMorphWeight );

    SW_EXPECT_EQUAL( 2.0f, listPose[0]._x );
    SW_EXPECT_EQUAL( 3.0f, listPose[2]._w );
    expectBindRow( 3u, 5.0f ); // A 의 둘째 본
    expectBindRow( 6u, 4.0f ); // B 의 본
    const float32* pFrameValue = reinterpret_cast<const float32*>( listPose.data() ) + 36;
    SW_EXPECT_EQUAL( shaderslot::kSkinMethodLinear, pFrameValue[0] );
    SW_EXPECT_EQUAL( 0.5f, pFrameValue[1] );
    SW_EXPECT_EQUAL( 0.0f, pFrameValue[2] );
    SW_EXPECT_EQUAL( shaderslot::kSkinMethodLinear, pFrameValue[3] );
    SW_EXPECT_EQUAL( 0.0f, pFrameValue[4] );
    SW_EXPECT_EQUAL( kStale, pFrameValue[5] ); // 마지막 float4 의 남는 칸은 풀이 채운다

    // 행 목록이 모자라면 두 본 모두 바인드 자세다. 듀얼 쿼터니언은 방식 값만 바꾼다(분해는 컴퓨트가 한다).
    entry._bDualQuaternion = SW_TRUE;
    entry._firstRow        = 100u;
    rowA.writePose( listPose.data(), listInverseBind, &entry, &listBoneRow, nullptr );
    expectBindRow( 0u, 4.0f );
    expectBindRow( 3u, 5.0f );
    SW_EXPECT_EQUAL( shaderslot::kSkinMethodDualQuaternion, pFrameValue[0] );
    SW_EXPECT_EQUAL( 0.0f, pFrameValue[1] );
    SW_EXPECT_EQUAL( shaderslot::kSkinMethodLinear, pFrameValue[3] );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 인스턴스: 예산이 모자라면 꼭 그리는 칸이 먼저 자리를 받고, 없어도 되는 칸은 오류 없이 빠진다
 * @details 인스턴스 셋에 예산은 둘 치다. 칸 0 이 없어도 되는 칸이면 칸 1 · 2 가 들어 칸 표가 칸 2 까지 서고, 표시를 칸 2 로 옮기면 다시 놓아 칸 0 · 1 이 든다(칸 표는 칸 1 까지).
 *          변이: 받은 차례로만 놓으면 첫 갱신에서 꼭 그리는 칸 2 가 빠져 `MeshDeformPoolLimit` 오류가 나고 칸 표가 칸 1 에서 끝난다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinInstanceBudgetPlacesRequiredSlotsFirst )
{
    test::FakeRHIDevice       device;
    const RHIUploadPhase      phase           = RHIUploadPhaseTestAccess::open( device );
    constexpr uint32          kBudgetVertices = 2u * Util::kVertexCount;
    const SkinBudgetTestInput input           = SkinBudgetTestInput::make();
    GPUDeformPool             pool;

    input.update( pool, phase, vector<uint8>{ SW_TRUE, SW_FALSE, SW_FALSE }, kBudgetVertices );
    SW_EXPECT_EQUAL( 2u, pool.getSkinInstanceCount() );
    SW_EXPECT_EQUAL( 3u, pool.getSkinResultOffsetCount() );

    input.update( pool, phase, vector<uint8>{ SW_FALSE, SW_FALSE, SW_TRUE }, kBudgetVertices );
    SW_EXPECT_EQUAL( 2u, pool.getSkinInstanceCount() );
    SW_EXPECT_EQUAL( 2u, pool.getSkinResultOffsetCount() );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 인스턴스: 모두 들면 없어도 되는 칸 표시가 바뀌어도 배치를 다시 놓지 않는다
 * @details 유닛이 뷰 경계를 넘나들 때마다 다시 놓으면 인스턴스 표를 다시 올리고 스킨 결과의 지난 벌(모션 벡터)을 버린다. 변이: 표시를 늘 견주면 둘째 갱신이 표를 다시 올린다.
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinInstanceOptionalMarkIsIgnoredWhileEverythingFits )
{
    test::FakeRHIDevice       device;
    const RHIUploadPhase      phase = RHIUploadPhaseTestAccess::open( device );
    const SkinBudgetTestInput input = SkinBudgetTestInput::make();
    GPUDeformPool             pool;

    input.update( pool, phase, vector<uint8>{ SW_TRUE, SW_FALSE, SW_FALSE }, Util::kMaxPoolVertices );
    SW_EXPECT_EQUAL( SkinBudgetTestInput::kInstanceCount, pool.getSkinInstanceCount() );
    const uint64 bytesBefore = device._bufferUpdateBytes;
    input.update( pool, phase, vector<uint8>{ SW_FALSE, SW_TRUE, SW_FALSE }, Util::kMaxPoolVertices );
    SW_EXPECT_EQUAL( bytesBefore, device._bufferUpdateBytes );
    SW_EXPECT_EQUAL( SkinBudgetTestInput::kInstanceCount, pool.getSkinInstanceCount() );
    pool.release( &device );
}

/** @brief [GPUSpanPoolUploadTest] 모프 풀 스킨 인스턴스: 꼭 그리는 칸끼리 예산을 넘으면 받은 차례로 놓고 넘친 칸을 오류로 알린다(예전과 같다) */
SW_TEST_CASE( GPUSpanPoolUploadTest, SkinInstanceRequiredOverflowIsReported )
{
    SW_EXPECT_LOG( "GPUDeformPool.MeshDeformPoolLimit" );
    test::FakeRHIDevice       device;
    const RHIUploadPhase      phase = RHIUploadPhaseTestAccess::open( device );
    const SkinBudgetTestInput input = SkinBudgetTestInput::make();
    GPUDeformPool             pool;

    input.update( pool, phase, vector<uint8>( SkinBudgetTestInput::kInstanceCount, SW_FALSE ), 2u * Util::kVertexCount );
    SW_EXPECT_EQUAL( 2u, pool.getSkinInstanceCount() );
    SW_EXPECT_EQUAL( 2u, pool.getSkinResultOffsetCount() );
    pool.release( &device );
}

/**
 * @brief [GPUSpanPoolUploadTest] 이웃 삼각형 표는 정점마다 (시작 거리, 삼각형 수)와, 모서리마다 감김 순의 다른 두 꼭짓점이다(mesh_morph.hlsl 이 읽는 배치)
 */
SW_TEST_CASE( GPUSpanPoolUploadTest, NeighborTableListsTheOtherTwoCorners )
{
    const vector<uint32> listIndex{ 0, 1, 2, 2, 1, 3 };
    vector<float4>       listElement{ float4{ 7.0f, 7.0f, 7.0f, 7.0f } }; // 앞 내용 뒤에 붙인다
    GPUMorphRestPool::appendNeighborTable( listIndex, 4, listElement );

    const float32 arrExpected[10][2] = { { 4, 1 }, { 5, 2 }, { 7, 2 }, { 9, 1 }, { 1, 2 }, { 2, 0 }, { 3, 2 }, { 0, 1 }, { 1, 3 }, { 2, 1 } };
    SW_REQUIRE_EQUAL( size_t( 11 ), listElement.size() );
    for ( size_t index = 0; index < 10; ++index )
    {
        SW_EXPECT_EQUAL( arrExpected[index][0], listElement[index + 1]._x );
        SW_EXPECT_EQUAL( arrExpected[index][1], listElement[index + 1]._y );
    }
}

SW_TEST_FILE_END()
