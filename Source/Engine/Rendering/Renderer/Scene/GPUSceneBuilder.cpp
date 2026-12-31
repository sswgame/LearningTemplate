#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Diagnostics/NanDiagnostic.h"
#include "Core/Math/DualQuaternion.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettings.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/GPUUploadQueue.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Scene/GPUInstanceHighlight.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/VFX/SceneVFXProviderSubsystem.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneTransformStorageSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    /** @brief 이번 프레임 수집의 입력입니다(레지스트리 목록과 지난 프레임과의 같음 여부). `populateMeshesFromScene` 이 한 번 정합니다. */
    struct GPUSceneBuilder::MeshCollectInput
    {
        Scene*                                _pScene{ nullptr };
        const PrimitiveRegistry*              _pPrimitives{ nullptr };
        const vector<PrimitiveInstanceEntry>* _pListInstanceEntry{ nullptr };
        uint32                                _meshCount{ 0 }; ///< 슬롯 공간에서 메시 컴포넌트 수(그 뒤가 인스턴스 배치 항목)
        uint32                                _slotCount{ 0 };
        bool                                  _bHasCache{ false };        ///< 지난 프레임 후보가 있다
        bool                                  _bSetSame{ false };         ///< 레지스트리 칸 배치 세대가 같다(칸 번호가 그대로)
        bool                                  _bPermutationSame{ false }; ///< 퍼뮤테이션 세대가 같다
    };

    /** @brief 수집 결과입니다. 두 수집(부분 · 전체)이 같은 뜻으로 채웁니다. */
    struct GPUSceneBuilder::MeshCollectResult
    {
        size_t _candidateCount{ 0 };
        bool   _bPartialDone{ false }; ///< 부분 수집으로 끝났다(false 면 전체 수집이 필요하거나 전체 수집의 결과)
        bool   _bKeysSame{ false };    ///< 배치 키가 지난 프레임과 같다(부분: 바뀐 후보 기준, 전체: 모든 후보의 키와 자리)
        bool   _bContentSame{ false }; ///< 내용이 지난 프레임과 같다(부분: 바뀐 후보가 없다, 전체: 모든 후보의 내용과 자리)
    };

    namespace
    {
        struct GPUSceneBuilderInternal
        {
            /**
             * @brief 팔레트 한 벌(과 모프 가중치)을 @p entry 가 정한 자리에 씁니다. 병렬 본문입니다 — 원본은 읽기만 하고 제 항목의 행 · 가중치 · 원본 칸에만 씁니다.
             * @details 선형이면 행 벡터 4x4 의 0, 1, 2번 열이다. 셰이더는 dot( float4( p, 1 ), 열 ) 로 옮긴다(mesh_skin.hlsl). 듀얼 쿼터니언이면 본 하나가
             *          실수부 · 허수부 · 스케일(xyz) 세 행이다 — 행렬을 `스케일 * 회전 * 이동` 으로 나눠 싣고, 셰이더가 스케일을 따로 섞어 회전 앞에 곱한다.
             *          모프 가중치는 [0, 1] 로 제한해 싣는다.
             */
            static void fillPalette( const GPUSkinPalette& entry, GPUSkinPaletteCollector::PaletteSource& source, float4* pRow, float32* pWeight )
            {
                if ( entry._morphWeightCount > 0 )
                {
                    float32* pTarget = pWeight + entry._firstMorphWeight;
                    for ( const float32 weight : *source._pListMorphWeight )
                    {
                        *pTarget++ = MathUtil::clamp( weight, 0.0f, 1.0f );
                    }
                }
                float4* pTarget = pRow + entry._firstRow;
                if ( entry._bDualQuaternion == SW_TRUE )
                {
                    for ( const float4x4& matrix : *source._pListPalette )
                    {
                        float3               scale{};
                        const DualQuaternion bone = DualQuaternion::fromMatrix( matrix, scale );
                        *pTarget++                = float4{ bone._real._x, bone._real._y, bone._real._z, bone._real._w };
                        *pTarget++                = float4{ bone._dual._x, bone._dual._y, bone._dual._z, bone._dual._w };
                        *pTarget++                = float4{ scale._x, scale._y, scale._z, 0.0f };
                    }
                }
                else
                {
                    for ( const float4x4& matrix : *source._pListPalette )
                    {
                        *pTarget++ = matrix.getColumn( 0 );
                        *pTarget++ = matrix.getColumn( 1 );
                        *pTarget++ = matrix.getColumn( 2 );
                    }
                }
#if defined( SW_DO_CHECKS )
                // GPU 로 가기 전 마지막 자리 — 실은 행을 한 번에 훑는다(듀얼 쿼터니언 변환이 낸 NaN 도 여기서 걸린다). 로그는 부른 스레드가 항목 차례로 남긴다.
                source._nonFiniteRow = NanDiagnostic::findFirstNonFinite( pRow + entry._firstRow, static_cast<size_t>( entry._boneCount ) * 3 );
#endif
            }

            /** @brief 카메라 가림 값을 셰이더 칸(`GPUInstance::_cameraFade`, binding_slots.hlsli)으로 담습니다. 처리하지 않는 값(None · 불투명도 1)은 0 입니다. */
            static uint32 packCameraFade( const InstanceCameraFade& fade )
            {
                if ( fade.isActive() == false )
                    return 0u;
                const float32 removed = 1.0f - MathUtil::saturate( fade._opacity );
                const uint32  amount  = MathUtil::roundToInt<uint32>( removed * static_cast<float32>( SW_INSTANCE_CAMERA_FADE_AMOUNT_MASK ) );
                return amount | ( fade._mode == CameraOcclusionMode::Hole ? SW_INSTANCE_CAMERA_FADE_HOLE : 0u );
            }

            /**
             * @brief raw 의 페이로드를 인스턴스에 옮깁니다. `_meshBatchIndex` 와 `_materialIndex` 는 그대로 둡니다. 배치 구성이 같을 때만 부릅니다.
             * @details 바뀜 판정은 옮긴 뒤 인스턴스 전체를 발행본과 비트 단위로 견준다(칸 목록을 두 번 적지 않게). 엡실론 비교는 매 프레임 엡실론 미만으로
             *          움직이는 물체를 영원히 "안 바뀜" 으로 보고 화면에 오차를 누적시킨다(DrawCandidate::operator== 와 같은 이유).
             */
            static void copyPayload( const GPUInstance& raw, GPUInstance& outInstance )
            {
                // 칸 목록을 따로 적지 않는다(셰이더 구조체 `InstanceData` 에 칸이 늘면 같이 옮겨진다). 배치가 정하는 두 칸만 되돌린다.
                const uint32 meshBatchIndex = outInstance._meshBatchIndex;
                const uint32 materialIndex  = outInstance._materialIndex;
                outInstance                 = raw;
                outInstance._meshBatchIndex = meshBatchIndex;
                outInstance._materialIndex  = materialIndex;
            }

            /**
             * @brief 월드 행렬이 거울 변환(위 3x3 의 행렬식이 음수)인지 판정합니다. 그런 인스턴스는 컬 모드를 뒤집어 그립니다.
             * @details 언리얼은 프리미티브의 LocalToWorld 행렬식 부호로 `bReverseCulling` 을 정하고, 유니티도 음수 스케일에서 와인딩을 뒤집는다.
             *          이동 행은 감김과 무관하므로 3x3 만 본다(원소 아홉 개의 곱이라 수집 경로에서 후보마다 불러도 된다).
             */
            static uint8 computeReverseCulling( const float4x4& world )
            {
                const float32 determinant = world._11 * ( world._22 * world._33 - world._23 * world._32 ) -
                                            world._12 * ( world._21 * world._33 - world._23 * world._31 ) +
                                            world._13 * ( world._21 * world._32 - world._22 * world._31 );
                return ( determinant < 0.0f ) ? SW_TRUE : SW_FALSE;
            }

            /**
             * @brief 원시 포인터로 받은 머티리얼의 소유권을 빌립니다.
             * @details Material 은 create() 로만 생성되므로(패스키 생성자) 언제나 shared_ptr 이 소유하고 있다.
             *          shared_from_this 가 실패하는 경우는 타입상 없으므로 "빌릴 수 없으면 그리지 않는다" 분기를 두지 않는다.
             */
            static shared_ptr<Material> shareMaterial( Material* pMaterial )
            {
                return ( pMaterial != nullptr ) ? pMaterial->shared_from_this() : nullptr;
            }
        };

        /** @class SnapshotParticleSink @brief 씬 서브시스템이 낸 입자를 스냅샷의 입자 한 벌에 싣습니다(`GPUSceneBuilder::populateParticleBatches`). */
        class SnapshotParticleSink final : public ISceneParticleSink
        {
        public:
            SnapshotParticleSink( const GPUSceneBuilder& builder, const PrimitiveRegistry& primitives, SharedVectorPool<uint32>& instanceSlotPool, GPUSceneSnapshot::Particles& outParticles )
                : _builder{ builder }
                , _primitives{ primitives }
                , _instanceSlotPool{ instanceSlotPool }
                , _particles{ outParticles }
            {
            }

            void addGPUParticles( const VFXGPUEmitterRequest& request, const BatchDesc& desc ) override
            {
                GPUParticleBatch& batch = _particles._listBatch.emplace_back();
                batch._request          = request;
                batch._bRibbon          = desc._bRibbon;
                batch._world            = desc._world;
                batch._sortPosition     = desc._sortPosition;
                batch._texturePath      = desc._texturePath;
                batch._bAdditive        = desc._bAdditive;
                batch._sortMode         = desc._sortMode;
                batch._sprite           = desc._sprite;
                batch._instanceFlags    = GPUSceneBuilder::makeInstanceFlags( desc._renderFlags );
            }
            void addGPUMeshEmitter( const VFXGPUEmitterRequest& request, const MeshInstanceBatch& batch, const float4x4& world, const float32 meshRadius ) override
            {
                if ( batch.isRegistered() == false )
                    return;
                SW_ASSERT( batch.getInstanceWriter() == ProcessorType::GPU );
                // 프리미티브 번호 → 인스턴스 칸. 마지막 메시 수집(이번 프레임이거나, 바뀐 것이 없어 건너뛴 프레임이면 지난 것 — 발행된 인스턴스와 같다)의 칸이다.
                // 투명 꼬리의 칸은 뷰마다 다시 놓이므로 받지 않는다(GPU 메시는 불투명 머티리얼만 — `ProcessorType`).
                const uint32               firstSlot = static_cast<uint32>( _primitives.getAll().size() ) + batch.getFirstEntrySlot();
                shared_ptr<vector<uint32>> pListSlot = _instanceSlotPool.allocate();
                pListSlot->reserve( batch.getCount() );
                for ( uint32 entryIndex = 0; entryIndex < batch.getCount(); ++entryIndex )
                {
                    pListSlot->push_back( _builder.findOpaqueInstanceSlot( firstSlot + entryIndex ).value_or( constant::InvalidIndex::kUint32 ) );
                }
                GPUVFXMeshEmitter& emitter = _particles._listMeshEmitter.emplace_back();
                emitter._request           = request;
                emitter._pListInstanceSlot = std::move( pListSlot );
                emitter._world             = world;
                emitter._meshRadius        = meshRadius;
                emitter._sizeScale         = world.getMaximumAxisLength();
            }

        private:
            const GPUSceneBuilder&       _builder;
            const PrimitiveRegistry&     _primitives;
            SharedVectorPool<uint32>&    _instanceSlotPool;
            GPUSceneSnapshot::Particles& _particles;
        };
    } // namespace

    void GPUSkinPaletteCollector::publish( vector<PaletteSource>& inoutListSource, GPUSceneSnapshot& inoutSnapshot )
    {
        finishPublish(); // 앞 채우기가 아래에서 고치는 항목 · 원본 목록을 읽는다
        _listFillSource.swap( inoutListSource );
        inoutSnapshot._listSkinPalette.clear();
        uint32 rowCount    = 0;
        uint32 weightCount = 0;
        for ( const PaletteSource& source : _listFillSource )
        {
            GPUSkinPalette entry{};
            entry._bDualQuaternion = source._method == SkinningMethod::DualQuaternion ? SW_TRUE : SW_FALSE;
            entry._mesh            = source._mesh;
            entry._skinSlot        = source._skinSlot;
            entry._lodIndex        = source._lodIndex;
            entry._bOptional       = source._bOptional;
            entry._firstRow        = rowCount;
            entry._boneCount       = static_cast<uint32>( source._pListPalette->size() );
            if ( source._pListMorphWeight != nullptr && source._pListMorphWeight->empty() == false )
            {
                entry._firstMorphWeight = weightCount;
                entry._morphWeightCount = static_cast<uint32>( source._pListMorphWeight->size() );
                weightCount += entry._morphWeightCount;
            }
            rowCount += entry._boneCount * 3;
            inoutSnapshot._listSkinPalette.push_back( entry );
        }

        // 풀의 배열은 비어서 오고 패킷이 다 놓은 것은 용량이 남아 있다 — 크기를 알고 한 번에 늘린다.
        shared_ptr<vector<float4>>  listRow    = _paletteRowPool.allocate();
        shared_ptr<vector<float32>> listWeight = _morphWeightPool.allocate();
        listRow->resize( rowCount );
        VectorUtil::resizeForOverwrite( *listWeight, weightCount ); // 전부 덮어쓴다. float4 는 생성자가 있어 `resize` 로 둔다

        _pJobEntry  = std::as_const( inoutSnapshot._listSkinPalette ).data();
        _pJobRow    = listRow->data();
        _pJobWeight = listWeight->data();
        // 스냅샷이 배열을 쥐므로 풀이 채우는 중에 다시 내주지 않는다.
        inoutSnapshot._pListSkinPaletteRow = std::move( listRow );
        inoutSnapshot._pListMorphWeight    = std::move( listWeight );
        if ( _listFillSource.empty() == false )
            _job.launchParallel( static_cast<uint32>( _listFillSource.size() ), SW_DELEGATE_METHOD( Delegate<void( uint32, uint32 )>, &GPUSkinPaletteCollector::fillPublishedRange, this ) );
    }

    void GPUSkinPaletteCollector::fillPublishedRange( uint32 begin, uint32 end )
    {
        // 읽기: 원본 배열 · 항목. 쓰기: 제 항목의 행 · 가중치 · 원본 칸(항목끼리 겹치지 않는다).
        PaletteSource* const pSource = _listFillSource.data();
        for ( uint32 index = begin; index < end; ++index )
        {
            GPUSceneBuilderInternal::fillPalette( _pJobEntry[index], pSource[index], _pJobRow, _pJobWeight );
        }
    }

    void GPUSkinPaletteCollector::finishPublish()
    {
        if ( _job.isPending() == false )
            return;
        SW_PROFILE_SCOPE( "GT.GPUScene.build.skinPalettesWait" );
        if ( _job.finish() == false )
            return;
#if defined( SW_DO_CHECKS )
        for ( size_t index = 0; index < _listFillSource.size(); ++index )
        {
            const PaletteSource& source = _listFillSource[index];
            if ( source._nonFiniteRow >= static_cast<size_t>( _pJobEntry[index]._boneCount ) * 3 )
                continue;
            // 셰이더는 NaN 정점을 조용히 버린다.
            const hashed_string owner = source._pOwner != nullptr ? source._pOwner->getOwnerName() : hashed_string{};
            SW_LOG_ERROR_ONCE_FOR_ID( "GPUSkinPalette.NonFiniteUpload", owner.view(), "Skin palette of '%#' uploads a non-finite row for bone %# (%#) - the skinned mesh disappears or explodes",
                                      source._pOwner != nullptr ? owner.c_str() : "crowd bucket", source._nonFiniteRow / 3, _pJobEntry[index]._bDualQuaternion == SW_TRUE ? "dual quaternion" : "linear" );
        }
#endif
        _listFillSource.clear(); // 메시 소유권을 프레임 너머로 잡지 않는다
    }

    void GPUSkinPaletteCollector::collect( const AnimationSubsystem& animation, GPUSceneSnapshot& inoutSnapshot )
    {
        // 게임 시계는 스킨이 없는 씬에도 흐른다 — 머티리얼 시간 · 구름 · 자동 노출이 이 값을 읽는다. VAT 는 군중 시계 그대로다(인스턴스 시간 오프셋이 이 시계 기준이다).
        // 셰이더 칸은 float 다 — 주기로 접어 보낸다(감사 C-12). 인스턴스 오프셋도 같은 접힌 시계로 잰다(`AnimationCrowd::getShaderClock`).
        inoutSnapshot._shaderTimeRolloverSeconds = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._shaderTimeRollover.toSeconds();
        inoutSnapshot._vertexAnimationTime       = animation.getCrowd().getShaderClock( Duration::fromSeconds( inoutSnapshot._shaderTimeRolloverSeconds ) );
        if ( animation.getSkeletalMeshCount() == 0 && inoutSnapshot._listSkinPalette.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.GPUScene.build.skinPalettes" );

        // 원본 모으기는 직렬(등록 차례가 항목 차례다), 행 채우기는 `publish` 가 워커에 넘긴다.
        _listSource.clear();
        // 레벨(평가 순서)이 아니라 등록된 유닛 전부를 본다. 유닛 하나가 빠지면(시체를 정리함) 레벨은 다음 평가까지 비어 있어, 레벨로 모으면
        // 그 프레임의 모든 스킨드 메시가 팔레트 없이(단위 행렬이며 바인드 포즈) 한 번 그려진다.
        for ( const SkeletalMeshComponent* pSkeletalMesh : animation.getSkeletalMeshes() )
        {
            // 자기 칸을 그리는 유닛만 자기 팔레트를 싣는다 — 군중 묶음과 나누는 유닛은 묶음의 칸을, VAT 유닛 · 스킨 없는 유닛은 칸 없이 그린다(`getSkinSlot` 과 같은 규칙).
            const uint32 skinSlot = pSkeletalMesh->getSkinSlot();
            if ( skinSlot == AnimationSkinAllocation::kNone || skinSlot != pSkeletalMesh->getOwnSkinSlot() )
                continue;
            _listSource.push_back( PaletteSource{ pSkeletalMesh->getMesh(), &pSkeletalMesh->getSkinPalette(), &pSkeletalMesh->getMorphWeights(), pSkeletalMesh,
                                                  pSkeletalMesh->getOwnSkinSlotKey(), pSkeletalMesh->getLODIndex(), pSkeletalMesh->getSkinningMethod(),
                                                  pSkeletalMesh->isSkinResultOptional() ? SW_TRUE : SW_FALSE } );
        }
        // 군중 묶음은 묶음 하나가 메시 하나, 결과 구간 하나, 팔레트 하나다(멤버가 몇이든). 가리키는 유닛이 있는 묶음만 그려진다.
        for ( const unique_ptr<AnimationCrowdBucket>& bucket : animation.getCrowd().getBuckets() )
        {
            if ( bucket->getReferenceCount() > 0 && bucket->getMesh() != nullptr )
            {
                // 멤버마다 단계가 다르다 — 모든 단계. 방식은 열쇠라 멤버가 같다
                _listSource.push_back( PaletteSource{ bucket->getMesh(), &bucket->getSkinPalette(), nullptr, nullptr, bucket->getSkinSlotKey(), constant::InvalidIndex::kUint32,
                                                      bucket->getSkinningMethod() } );
            }
        }
        publish( _listSource, inoutSnapshot );
    }

    void GPUSceneBuilder::invalidateBuildCache()
    {
        _listBuiltCandidate.clear();
        _lastCameraPosition            = float3{};
        _lastTransparentSortAxis       = float3{};
        _lastPrimitiveLayoutGeneration = 0;
        _lastPermutationGeneration     = 0;
        _snapshot._bCPUDirty           = SW_TRUE;
    }

    void GPUSceneBuilder::clear()
    {
        _skinPaletteCollector.finishPublish(); // 빌드 도중(`populateMeshesFromScene`)에도 불린다
        _instanceRing.clear();
        _snapshot._pListInstance.reset();
        _snapshot._pListInstanceSlot.reset();
        _snapshot._pListInstanceSlotBase.reset();
        _snapshot._listDirtyOrderRange.clear();
        _listSlotSerial.clear();
        _instanceOrder.clear();
        _snapshot.clearBatches();
        _particleSorter.clear( _snapshot._particles );
        _batchElementTable.clear(); // 배치 목록과 나란한 표다. 함께 비운다.
        // 머티리얼 레지스트리는 "그룹 목록(스냅샷)" 과 "셰이더 경로에서 인덱스를 찾는 맵" 이 한 몸이다. 목록만 지우면 맵이 옛 인덱스를
        // 반환하고 GPUMaterialRegistry::getOrCreateMaterialGroup 가 범위 밖이라 조용히 건너뛴다. 그러면 배치에 머티리얼 버퍼가 실리지 않아 폴백(0)으로
        // 그려지고, 투명 머티리얼은 알파 0이라 화면에서 사라진다(백엔드 교체 뒤 유리 큐브가 없어지던 원인이다).
        _materialRegistry.reset( _snapshot );
        _listScratchCandidate.clear();
        _includedCount = 0;
        _listScratchRaw.clear();
        _listScratchOpaqueEntry.clear();
        _listScratchOpaqueIndex.clear();
        _listScratchTransparentIndex.clear();
        _opaqueBatchKey.clear();
        _listMaterialPendingSlot.clear();
        _listMaterialRetrySlot.clear();
        _bPartitionStale              = SW_FALSE;
        _bBatchHighlightStale         = SW_TRUE;
        _snapshot._highlightStyleMask = 0;
        invalidateBuildCache();
    }

    void GPUSceneBuilder::setMergeBatchesAcrossMaterials( bool bMerge )
    {
        const uint8 value = bMerge ? 1 : 0;
        if ( _bMergeAcrossMaterials == value )
            return;
        _bMergeAcrossMaterials = value;
        // 합치기 여부가 배치 키를 바꾼다. 곧 원소 구성이 달라진다. 영속 인덱스를 그대로 두면 바꾸기 전 기준의 슬롯이 남는다.
        _materialRegistry.reset( _snapshot );
        invalidateBuildCache();
    }

    Material* GPUSceneBuilder::batchKeyMaterial( Material* pMaterial, uint64 permutationHash )
    {
        if ( _bMergeAcrossMaterials == SW_FALSE || pMaterial == nullptr )
            return pMaterial;
        // 대표는 퍼뮤테이션 단위다. 셰이더 경로만 보면 같은 .hlsl 을 쓰지만 정적 스위치가 다른 머티리얼이
        // 한 배치로 합쳐지고, 배치는 PSO 하나로 그리므로 한쪽 퍼뮤테이션이 통째로 버려진다.
        return _mapShaderRepresentative.try_emplace( permutationHash, pMaterial ).first->second;
    }

    void GPUSceneBuilder::rebuildPartitionTables()
    {
        const uint32 count = static_cast<uint32>( _listScratchCandidate.size() );
        _listScratchOpaqueIndex.clear();
        _listScratchOpaqueIndex.reserve( count );
        _listScratchTransparentIndex.clear();
        _listScratchTransparentIndex.reserve( count );
        _mapShaderRepresentative.clear();
        _mapScratchFirstSlot.clear();
        for ( uint32 instanceIndex = 0; instanceIndex < count; ++instanceIndex )
        {
            // 후보 번호는 레지스트리 칸 번호다 — 실리지 않은 칸(빈 칸 · 숨김 · 준비 안 된 머티리얼)은 구멍이라 건너뛴다.
            if ( isCandidateIncluded( instanceIndex ) == false )
                continue;
            ( _listScratchCandidate[instanceIndex].isTransparent() ? _listScratchTransparentIndex : _listScratchOpaqueIndex ).push_back( instanceIndex );
        }

        // 키는 후보마다 독립이고 후보 · 머티리얼 · 메시를 저마다 역참조해(캐시 미스) 나누기에서 가장 크다. 워커가 나눠 채운다.
        // 읽기: 후보 배열 · 후보 번호 · 머티리얼과 메시의 값. 쓰기: 제 항목 하나. 공유 쓰기 없음.
        struct KeyJob
        {
            const DrawCandidate* _pCandidate{ nullptr };
            const uint32*        _pSourceIndex{ nullptr };
            bool                 _bMergeAcrossMaterials{ false };

            void operator()( uint32 entryIndex, SortEntry& outEntry ) const
            {
                outEntry._sourceIndex = _pSourceIndex[entryIndex];
                outEntry._key         = makeCandidateSortKey( _pCandidate[outEntry._sourceIndex], _bMergeAcrossMaterials );
            }
        };
        _listScratchOpaqueEntry.resize( _listScratchOpaqueIndex.size() );
        const KeyJob keyJob{ std::as_const( _listScratchCandidate ).data(), std::as_const( _listScratchOpaqueIndex ).data(), _bMergeAcrossMaterials != SW_FALSE };
        EngineThreadAccess::parallelFor( span<SortEntry>( _listScratchOpaqueEntry ), ParallelSchedule::byCost(), keyJob );

        // 대표 머티리얼과 순위는 "처음 만난 것" 이라 칸 순서가 곧 결과다. 직렬로 두고, 이어진 항목 배열과 해시 표만 읽는다.
        // 항목이 칸 순이므로 처음 넣은 값이 그 주소를 쓴 가장 작은 칸 번호다(조회와 삽입을 한 번에).
        for ( SortEntry& entry : _listScratchOpaqueEntry )
        {
            applyBatchKeyMaterial( entry._key );
            entry._materialRank = _mapScratchFirstSlot.try_emplace( entry._key._pMaterial, entry._sourceIndex ).first->second;
            entry._meshRank     = _mapScratchFirstSlot.try_emplace( entry._key._pMesh, entry._sourceIndex ).first->second;
            entry._instanceRank = _mapScratchFirstSlot.try_emplace( entry._key._pInstance, entry._sourceIndex ).first->second;
        }

        if ( _listScratchOpaqueEntry.empty() == false )
        {
            // 정렬 순서가 곧 멀티 드로우 그룹의 길이다. 드로우 루프는 (PSO, 머티리얼 버퍼, 머티리얼 CB, 텍스처)가 같은
            // 연속 배치를 한 번의 drawIndirect(멀티 드로우)로 내므로, 그것들이 앞 키여야 그룹이 길다. 메시는 정점 풀 하나라 키가 아니어도
            // 되지만 풀 밖 메시(예산 초과)끼리 모이도록 뒤에 둔다. 이 순서의 이득은 상태 변경이 아니라 호출 수다
            // (상태 변경만 줄이는 순서는 측정 잡음 범위였다).
            // 그리기 띠 → 차례가 맨 앞이다 — 렌더 상태가 정한 띠(그려진 것에 기대는 머티리얼은 뒤)와 머티리얼이 정한 순서는 호출 수보다 앞선다
            // (보통 머티리얼은 모두 띠 0 · 차례 0 이라 이득을 잃지 않는다).
            // 전순서라 구간으로 나눠 정렬하고 합쳐도 한 번에 정렬한 것과 같다.
            constexpr uint32 kSortRunLength = 512; // 구간 하나가 수십 us 라 디스패치보다 크다
            TaskSubsystem::parallelSort( EngineThreadAccess::findTaskPool(), _listScratchOpaqueEntry, _listScratchMergeEntry, kSortRunLength, []( const SortEntry& entryA, const SortEntry& entryB )
            { return SortEntry::isDrawnBefore( entryA, entryB ); } );
        }
        _uniqueRankTieAddress.clear();
        for ( size_t entryIndex = 1; entryIndex < _listScratchOpaqueEntry.size(); ++entryIndex )
        {
            appendRankTieAddress( _listScratchOpaqueEntry[entryIndex - 1]._key, _listScratchOpaqueEntry[entryIndex]._key );
        }
        // 배치 방출은 불투명과 투명이 같은 함수를 쓰고, 그 함수는 후보 인덱스 배열을 받는다. 그래서 정렬된 항목에서 인덱스만 뽑아 둔다.
        _bPartitionStale = SW_FALSE;
        _listScratchOpaqueIndex.resize( _listScratchOpaqueEntry.size() );
        for ( size_t entryIndex = 0; entryIndex < _listScratchOpaqueEntry.size(); ++entryIndex )
        {
            _listScratchOpaqueIndex[entryIndex] = _listScratchOpaqueEntry[entryIndex]._sourceIndex;
        }
    }

    void GPUSceneBuilder::appendRankTieAddress( const SortKey& keyA, const SortKey& keyB )
    {
        if ( keyA.compareDrawOrder( keyB ) != 0 )
            return;
        const void* pAddressA = keyA._pInstance;
        const void* pAddressB = keyB._pInstance;
        if ( keyA._pMaterial != keyB._pMaterial )
        {
            pAddressA = keyA._pMaterial;
            pAddressB = keyB._pMaterial;
        }
        else if ( keyA._pMesh != keyB._pMesh )
        {
            pAddressA = keyA._pMesh;
            pAddressB = keyB._pMesh;
        }
        else if ( keyA._pInstance == keyB._pInstance )
        {
            return; // 같은 키(한 배치)
        }
        _uniqueRankTieAddress.insert( pAddressA );
        _uniqueRankTieAddress.insert( pAddressB );
    }

    bool GPUSceneBuilder::swapSingleInstanceBatchMeshes()
    {
        SW_PROFILE_SCOPE( "GT.GPUScene.build.meshSwap" );
        const vector<GPUInstance>* pListPrevious       = _instanceRing.getPublished();
        const uint32               opaqueInstanceCount = _snapshot.getOpaqueInstanceCount();
        // 불투명 차례 = 나누기 항목 자리(항목 순서로 방출했다). 둘의 수가 다르면 그 대응을 쓸 수 없다. 발행본은 칸 순이다(원소 번호 = 후보 번호).
        const bool bNoMapping = pListPrevious == nullptr || _bPartitionStale != SW_FALSE || pListPrevious->size() != _listScratchCandidate.size() ||
                                _listScratchOpaqueEntry.size() != opaqueInstanceCount;
        if ( bNoMapping )
            return false;
        const uint32 opaqueBatchCount = _snapshot.getOpaqueBatchCount();
        // 먼저 모두 본다 — 하나라도 안 되면 아무것도 바꾸지 않는다(다시 나누기가 처음부터 만든다).
        for ( const uint32 candidateIndex : _listMeshSwapCandidate )
        {
            if ( candidateIndex >= pListPrevious->size() )
                return false;
            const uint32 batchIndex = ( *pListPrevious )[candidateIndex]._meshBatchIndex;
            if ( batchIndex >= opaqueBatchCount )
                return false;
            const GPUMeshBatch& batch = _snapshot.getAllBatches()[batchIndex];
            // 인스턴스 하나짜리 배치만 바꾼다 — 그 칸의 차례는 배치의 시작이다.
            const uint32 order           = batch._instanceBase;
            const bool   bSingleInstance = batch._instanceCount == 1 && batch._lodLevelCount == 0;
            if ( bSingleInstance == false || order >= opaqueInstanceCount )
                return false;
            if ( _listScratchOpaqueEntry[order]._sourceIndex != candidateIndex || canSwapMeshInPlace( order ) == false )
                return false;
        }
        vector_reference<GPUMeshBatch> listBatch = _snapshot.getMutableBatches();
        for ( const uint32 candidateIndex : _listMeshSwapCandidate )
        {
            const DrawCandidate& candidate  = _listScratchCandidate[candidateIndex];
            const uint32         batchIndex = ( *pListPrevious )[candidateIndex]._meshBatchIndex;
            GPUMeshBatch&        batch      = listBatch[batchIndex];
            batch._mesh                     = candidate._mesh; // 소유권은 후보의 것을 함께 싣는다(`emitBatch` 와 같다)
            if ( batchIndex < _opaqueBatchKey.size() )
                _opaqueBatchKey.replaceMesh( batchIndex, candidate._mesh.get() );
            batch._indexCount = candidate._sectionIndexCount > 0 ? candidate._sectionIndexCount : candidate._mesh->getIndexCount();
            _listScratchOpaqueEntry[batch._instanceBase]._key.setMesh( candidate._mesh.get() );
        }
        SW_PROFILE_COUNT( "GT.GPUScene.build.meshSwapCount", _listMeshSwapCandidate.size() );
        return true;
    }

    bool GPUSceneBuilder::canSwapMeshInPlace( uint32 entryIndex ) const
    {
        // 항목 키에 후보의 지금 메시를 얹는다. 바꾸지 않는 항목은 그대로이고, 함께 바꾸는 이웃은 바뀐 뒤 키로 견준다.
        auto keyAfterSwap = [this]( size_t index )
        {
            SortKey key = _listScratchOpaqueEntry[index]._key;
            key.setMesh( _listScratchCandidate[_listScratchOpaqueEntry[index]._sourceIndex]._mesh.get() );
            return key;
        };
        const SortKey& oldKey = _listScratchOpaqueEntry[entryIndex]._key;
        const SortKey  newKey = keyAfterSwap( entryIndex );
        if ( isRankTieAddress( oldKey._pMesh ) || isRankTieAddress( newKey._pMesh ) )
            return false;
        // 머티리얼이 다른 이웃은 머티리얼 값 · 순위가 차례를 정해 메시와 무관하다. 같은 머티리얼 안은 메시 에셋 → 구간 값 순이라 이웃만 보면 된다.
        if ( entryIndex > 0 )
        {
            const SortKey previousKey = keyAfterSwap( entryIndex - 1 );
            if ( previousKey._pMaterial == newKey._pMaterial && previousKey.compareDrawOrder( newKey ) >= 0 )
                return false;
        }
        if ( entryIndex + 1 < _listScratchOpaqueEntry.size() )
        {
            const SortKey nextKey = keyAfterSwap( entryIndex + 1 );
            if ( nextKey._pMaterial == newKey._pMaterial && newKey.compareDrawOrder( nextKey ) >= 0 )
                return false;
        }
        return true;
    }

    void GPUSceneBuilder::SortKey::setMesh( Mesh* pMesh )
    {
        _pMesh     = pMesh;
        _meshOrder = pMesh != nullptr ? pMesh->getSourceAssetHash() : 0u;
    }

    GPUSceneBuilder::SortKey GPUSceneBuilder::makeOpaqueSortKey( const DrawCandidate& candidate )
    {
        SortKey key = makeCandidateSortKey( candidate, _bMergeAcrossMaterials != SW_FALSE );
        applyBatchKeyMaterial( key );
        return key;
    }

    void GPUSceneBuilder::applyBatchKeyMaterial( SortKey& inoutKey )
    {
        // 합치기가 켜져 있으면 같은 퍼뮤테이션은 머티리얼과 인스턴스가 달라도 한 키다. 파라미터는 원소 인덱스로 읽는다.
        // 대표는 주소로만 견준다. 구성원 고치기만 이어지면 대표를 정한 머티리얼이 이미 해제됐을 수 있어 역참조하지 않는다.
        inoutKey._pMaterial = batchKeyMaterial( inoutKey._pMaterial, inoutKey._permutationHash );
    }

    GPUSceneBuilder::SortKey GPUSceneBuilder::makeCandidateSortKey( const DrawCandidate& candidate, bool bMergeAcrossMaterials )
    {
        Material* const pMaterial = candidate._material.get();
        // 합치기가 켜져 있으면 머티리얼은 차례를 가르지 않는다 — 차례는 퍼뮤테이션을 먼저 견주고 같은 퍼뮤테이션은 대표가 하나다.
        const bool bOrderByMaterial = bMergeAcrossMaterials == false && pMaterial != nullptr;
        return SortKey{ candidate._mesh.get(),
                        candidate._sectionFirstIndex,
                        candidate._sectionIndexCount,
                        pMaterial,
                        bMergeAcrossMaterials ? nullptr : candidate._instance.get(),
                        candidate._lodContentID.getKey(),
                        candidate._permutationHash,
                        candidate._bReverseCulling,
                        candidate._bStaticShadowCaster,
                        pMaterial != nullptr ? pMaterial->getOpaqueDrawOrder() : OpaqueDrawOrder::Ordinary,
                        getCandidateRenderQueue( candidate ),
                        bOrderByMaterial ? pMaterial->getAssetIDHash() : 0u,
                        candidate._mesh != nullptr ? candidate._mesh->getSourceAssetHash() : 0u };
    }

    void GPUSceneBuilder::appendDirtySlots( span<const uint32> listSlot, bool& inoutbTooManyRuns )
    {
        if ( inoutbTooManyRuns )
            return;
        if ( GPUInstanceDirtyRange::appendSlots( _snapshot._listDirtyInstanceRange, listSlot, GPUInstanceDirtyRange::kMaxRunCount ) == false )
            inoutbTooManyRuns = true;
    }

    // 길이 유지(긴 함수 정리 기준): 확인 → 칸 쓰기 → 차례 다시 쓰기 → 꼬리 순서가 한 덩어리다 — 확인을 모두 마친 뒤에야 고치기 시작해야 실패가 아무것도 남기지 않는다.
    bool GPUSceneBuilder::patchBatchMembership()
    {
        SW_PROFILE_SCOPE( "GT.GPUScene.build.patchMembers" );
        const vector<GPUInstance>* pListPrevious       = _instanceRing.getPublished();
        const uint32               candidateCount      = static_cast<uint32>( _listScratchCandidate.size() );
        const uint32               opaqueBatchCount    = _snapshot.getOpaqueBatchCount();
        const uint32               opaqueInstanceCount = _snapshot.getOpaqueInstanceCount();
        // 발행본(칸 순)이 지난 칸 수 이하이고 배치 키 표 · 차례가 지난 방출과 맞아야 한다. 칸 수는 끝에 붙은 칸만큼 늘 수 있다(새 칸은 구멍으로 시작한다).
        const bool bUsable = pListPrevious != nullptr && pListPrevious->empty() == false && pListPrevious->size() <= candidateCount && _opaqueBatchKey.size() == opaqueBatchCount &&
                             opaqueInstanceCount <= _instanceOrder.getCount() && _listCandidateMaterialElement.size() <= candidateCount;
        if ( bUsable == false )
            return false;
        const vector<GPUInstance>& listPrevious = *pListPrevious;

        // 1) 확인 — 여기서는 아무것도 고치지 않는다(실패하면 부르는 쪽이 다시 나눈다). 빠지는 후보는 지난 배치에 있어야 하고, 들어가는 후보는 실린 칸이어야 한다.
        // 투명 칸은 표시만 한다. 꼬리의 차례는 깊이 순이라 4 가 통째로 다시 방출한다.
        // 배치 차례가 달라질 수 있는 변화(순위로 갈린 주소가 드나듦 · 배치가 빔 · 새 배치)는 표시해 두고 3 에서 배치만 다시 줄 세운다.
        bool bReorder = false;
        _membershipPatch.reset( candidateCount );
        _listScratchBatchCount.resize( opaqueBatchCount );
        const vector<GPUMeshBatch>& listBatchBefore = _snapshot.getAllBatches();
        for ( uint32 batchIndex = 0; batchIndex < opaqueBatchCount; ++batchIndex )
        {
            _listScratchBatchCount[batchIndex] = listBatchBefore[batchIndex]._instanceCount;
        }
        for ( const uint32 candidateIndex : _listMembershipLeave )
        {
            const uint32 batchIndex = candidateIndex < listPrevious.size() ? listPrevious[candidateIndex]._meshBatchIndex : GPUSceneSlotBuffer::kHoleBatchIndex;
            if ( batchIndex >= listBatchBefore.size() )
                return false;
            if ( batchIndex >= opaqueBatchCount )
            {
                _membershipPatch.markTransparent( candidateIndex, GPUBatchMemberFlag::Leave );
                continue;
            }
            if ( _listScratchBatchCount[batchIndex] == 0u )
                return false;
            // 배치 안 차례는 칸 순이다 — 그 배치의 구간에 실려 있어야 뺄 수 있다.
            const GPUMeshBatch& batch      = listBatchBefore[batchIndex];
            const uint32*       pBatchSlot = _instanceOrder.getSlots().data() + batch._instanceBase;
            if ( std::binary_search( pBatchSlot, pBatchSlot + batch._instanceCount, candidateIndex ) == false )
                return false;
            --_listScratchBatchCount[batchIndex];
            const bool bBatchEmptied = _listScratchBatchCount[batchIndex] == 0u;
            bReorder                 = bReorder || bBatchEmptied || isRankTieKey( _opaqueBatchKey[batchIndex] );
            _membershipPatch.markLeave( batchIndex, candidateIndex );
        }
        // 처음 보는 키는 불투명 배치 끝(투명 꼬리 앞)에 새 배치로 붙였다가 3 이 제자리로 옮긴다(언리얼 GPUScene 은 바뀐 프리미티브의 드로우 명령만
        // 다시 캐시하고, 유니티 GPU Resident Drawer 는 키가 바뀐 인스턴스만 옮긴다). 끝에 그대로 두면 머티리얼이 준비된(비동기 도착) 차례가 배치 차례로 남아 실행마다 그리기 차례가 갈린다.
        _listScratchFreshBatchHead.clear();
        _listScratchFreshBatchKey.clear();
        for ( const uint32 candidateIndex : _listMembershipEnter )
        {
            if ( candidateIndex >= candidateCount || isCandidateIncluded( candidateIndex ) == false )
                return false;
            const DrawCandidate& candidate = _listScratchCandidate[candidateIndex];
            if ( candidate.isTransparent() )
            {
                _membershipPatch.markTransparent( candidateIndex, GPUBatchMemberFlag::Enter );
                continue;
            }
            const SortKey key        = makeOpaqueSortKey( candidate );
            uint32        batchIndex = _opaqueBatchKey.find( key );
            bReorder                 = bReorder || isRankTieKey( key );
            // shortcut: 이번 고치기에서 새로 붙일 배치는 하나씩 훑는다 — 한 빌드에 처음 보는 키는 몇 개뿐이다(퍼뮤테이션 하나를 켜면 키 하나). 수백이 되면 맵에 함께 넣는다.
            for ( uint32 fresh = 0; fresh < _listScratchFreshBatchHead.size() && batchIndex == kInvalidCandidateIndex; ++fresh )
            {
                if ( _listScratchFreshBatchKey[fresh] == key )
                    batchIndex = opaqueBatchCount + fresh;
            }
            if ( batchIndex == kInvalidCandidateIndex )
            {
                bReorder   = true;
                batchIndex = opaqueBatchCount + static_cast<uint32>( _listScratchFreshBatchHead.size() );
                _listScratchFreshBatchHead.push_back( candidateIndex );
                _listScratchFreshBatchKey.push_back( key );
                _listScratchBatchCount.push_back( 0u );
            }
            ++_listScratchBatchCount[batchIndex];
            _membershipPatch.addEnter( batchIndex, candidateIndex );
        }
        const uint32 freshBatchCount = static_cast<uint32>( _listScratchFreshBatchHead.size() );

        // 2) 칸 쓰기 — 쓰기 슬롯을 발행본에 맞추고(바뀐 구간만), 빠진 칸은 구멍 · 들어온 칸은 새 인스턴스로 쓴다. 다른 칸은 배치 번호가 그대로라 손대지 않는다.
        _snapshot._listDirtyInstanceRange.clear();
        _snapshot._bAllInstancesDirty = SW_FALSE;
        bool bTooManyRuns             = false;
        _listCandidateMaterialElement.resize( candidateCount, 0u );
        // 더티가 많으면 4 가 드나들지 않은 칸을 모두 새로 쓴다. 쓰기 슬롯을 발행본에 맞추는 복사와 더티 항목마다의 직렬 접기가 필요 없다. 회전 수도 0 부터 다시 센다.
        const bool bSweepAll = shouldRefreshAllInstances();
        if ( bSweepAll )
            _snapshot._spinInstanceCount = 0;
        else
            syncWriteSlotFromPublished();
        vector<GPUInstance>& listPendingJob = allocateInstanceWriteSlot();
        if ( bSweepAll )
            listPendingJob.resize( listPrevious.size() );                        // 낡은 슬롯이 더 길면 아래에서 는 칸이 구멍이 되도록 먼저 자른다
        listPendingJob.resize( candidateCount, GPUSceneSlotBuffer::makeHole() ); // 끝에 붙은 칸은 구멍으로 시작한다(받는 쪽은 늘어난 칸을 통째로 받는다)
        if ( freshBatchCount > 0 )
        {
            // 새 배치는 불투명 끝에 붙는다 — 투명 꼬리를 먼저 잘라 낸다(4 의 꼬리 재방출이 새 배치 번호 뒤에 다시 붙인다). 구간은 빈 채로 붙이고 3 의 차례 다시 쓰기가 채운다.
            _snapshot.truncateToOpaqueBatches();
            for ( uint32 fresh = 0; fresh < freshBatchCount; ++fresh )
            {
                const SortKey& key   = _listScratchFreshBatchKey[fresh];
                GPUMeshBatch   batch = makeBatchHead( _listScratchCandidate[_listScratchFreshBatchHead[fresh]], BlendMode::Opaque );
                batch._instanceBase  = _snapshot.getOpaqueInstanceCount();
                batch._visibleBase   = _snapshot.getNextVisibleBase();
                _snapshot.appendBatch( std::move( batch ) );
                _opaqueBatchKey.append( key );
            }
        }
        const uint32                   patchedBatchCount = opaqueBatchCount + freshBatchCount;
        vector_reference<GPUMeshBatch> listBatch         = _snapshot.getMutableBatches();
        _listScratchDirtySlot.clear();
        // 원소 표: 배치의 지난 구간이 원소 하나이고 들어오는 칸도 그 원소면 드나든 뒤에도 같다(빈 배치는 3 이 버린다). 그 밖의 드나든 배치만 구성원을 훑어 다시 쓴다.
        // 새 배치는 늘 다시 쓴다(그 번호의 지난 구간은 투명 꼬리의 것이다). 원소 실패는 배치의 머티리얼 그룹에 달려 구성원 모두가 함께 받거나 함께 못 받는다
        // (머티리얼 없는 후보는 실리지 않는다). 그래서 남은 구성원이 모두 원소 없이 지난 원소만 남는 배치는 생기지 않는다.
        _listScratchElementStale.assign( patchedBatchCount, SW_FALSE );
        const auto findSoleElement = [this, opaqueBatchCount]( uint32 batchIndex )
        {
            if ( batchIndex >= opaqueBatchCount || _batchElementTable.getBatchRanges()[batchIndex]._count != 1u )
                return kInvalidMaterialElement;
            return _batchElementTable.getElementIndices()[_batchElementTable.getBatchRanges()[batchIndex]._start];
        };
        for ( const uint32 candidateIndex : _listMembershipLeave )
        {
            const uint32 batchIndex = listPrevious[candidateIndex]._meshBatchIndex;
            const bool   bOpaque    = batchIndex < opaqueBatchCount; // 강조 비트와 여기서 고치는 원소 표는 불투명 배치의 것이다
            // 배치 강조 비트는 구성원 강조의 합이라, 강조 있는 칸이 드나들 때만 다시 센다(다른 칸에 강조가 있어도 전 인스턴스를 훑지 않는다).
            if ( bOpaque && listPrevious[candidateIndex]._highlight != 0u )
                _bBatchHighlightStale = SW_TRUE;
            if ( bOpaque && findSoleElement( batchIndex ) == kInvalidMaterialElement )
                _listScratchElementStale[batchIndex] = SW_TRUE;
            if ( listPrevious[candidateIndex]._spinSeed != 0u && _snapshot._spinInstanceCount > 0u )
                --_snapshot._spinInstanceCount;
            listPendingJob[candidateIndex] = GPUSceneSlotBuffer::makeHole();
            _listScratchDirtySlot.push_back( candidateIndex );
        }
        for ( const GPUBatchMembershipPatch::MemberEntry& enter : _membershipPatch.getEntries() )
        {
            const DrawCandidate& candidate             = _listScratchCandidate[enter._slot];
            GPUInstance&         instance              = listPendingJob[enter._slot]; // 지역 사본을 거치지 않고 칸에 바로 쓴다
            instance                                   = _listScratchRaw[enter._slot];
            instance._meshBatchIndex                   = enter._batchIndex;
            instance._materialIndex                    = _materialRegistry.assignMaterialElement( candidate._material, candidate._instance, listBatch[enter._batchIndex]._materialGroup, _snapshot );
            _listCandidateMaterialElement[enter._slot] = instance._materialIndex;
            _listScratchDirtySlot.push_back( enter._slot );
            if ( instance._materialIndex != kInvalidMaterialElement && instance._materialIndex != findSoleElement( enter._batchIndex ) )
                _listScratchElementStale[enter._batchIndex] = SW_TRUE;
            if ( instance._highlight != 0u )
                _bBatchHighlightStale = SW_TRUE;
            if ( instance._materialIndex == kInvalidMaterialElement )
            {
                instance = GPUSceneSlotBuffer::makeHole(); // 원소가 없으면 그리지 않는다(`emitBatch` 와 같다)
                continue;
            }
            if ( instance._spinSeed != 0u )
                ++_snapshot._spinInstanceCount;
        }
        // 꼬리 재방출은 원소를 다시 묻지 않고 이 배열에서 읽는다. 들어온 투명 칸의 원소를 미리 정해 둔다(칸 내용은 꼬리가 쓴다).
        for ( const uint32 candidateIndex : _listMembershipEnter )
        {
            const DrawCandidate& candidate = _listScratchCandidate[candidateIndex];
            if ( candidate.isTransparent() == false )
                continue;
            const uint32 groupIndex                       = _materialRegistry.getOrCreateMaterialGroup( candidate._material.get(), _snapshot );
            _listCandidateMaterialElement[candidateIndex] = _materialRegistry.assignMaterialElement( candidate._material, candidate._instance, groupIndex, _snapshot );
        }
        VectorUtil::sortUnique( _listScratchDirtySlot ); // 키가 바뀐 후보는 빠짐 · 들어옴 둘 다다
        appendDirtySlots( _listScratchDirtySlot, bTooManyRuns );

        // 3) 차례 다시 쓰기 — 배치 순서는 그대로 두고 배치마다 남은 구성원과 들어온 구성원을 칸 순으로 섞는다. 배치 표의 차례 · 가시 구간과 원소 표를 함께 다시 쓴다.
        _membershipPatch.rewriteOrder( listBatch.data(), patchedBatchCount, opaqueBatchCount, _instanceOrder );
        const vector<uint32>& listOrderSlot = _instanceOrder.getSlots();
        // 머리 원소는 첫 구성원의 것이다(`emitBatch` 와 같다 — 렌더 스레드가 상수 버퍼 · 텍스처 슬롯을 그 원소의 사본으로 채운다). 첫 구성원이 빠진 배치에 옛 원소를 두면
        // 그 원소가 회수된 뒤 빈 원소를 가리킨다. LOD 단계 배치는 앞선 머리의 값을 받는다.
        uint32 headElement = 0;
        for ( uint32 batchIndex = 0; batchIndex < patchedBatchCount; ++batchIndex )
        {
            GPUMeshBatch& batch = listBatch[batchIndex];
            if ( batch._instanceCount > 0u )
                headElement = _listCandidateMaterialElement[listOrderSlot[batch._instanceBase]];
            batch._materialIndex = headElement;
        }
        // 원소 표는 배치 구간과 나란하다 — 회수 스탬프가 지금 구성원의 원소를 보도록 새 구간으로 다시 쓴다(투명 꼬리는 재방출이 붙인다).
        // 원소 구성이 그대로인 배치는 지난 구간을 베낀다(구성원을 읽지 않는다).
        std::swap( _batchElementTable, _scratchElementTable );
        _batchElementTable.clear();
        for ( uint32 batchIndex = 0; batchIndex < patchedBatchCount; ++batchIndex )
        {
            if ( _listScratchElementStale[batchIndex] == SW_FALSE )
            {
                _batchElementTable.appendBatchFrom( _scratchElementTable, batchIndex );
                continue;
            }
            const GPUMeshBatch& batch = listBatch[batchIndex];
            _batchElementTable.beginBatch();
            for ( uint32 order = batch._instanceBase; order < batch._instanceBase + batch._instanceCount; ++order )
            {
                // 원소는 칸마다의 `uint32` 배열에서 읽는다(인스턴스 배열을 보폭 크게 훑지 않는다). 원소를 못 받은 칸은 `emitBatch` 처럼 뺀다.
                const uint32 elementIndex = _listCandidateMaterialElement[listOrderSlot[order]];
                if ( elementIndex != kInvalidMaterialElement )
                    _batchElementTable.appendElement( elementIndex );
            }
        }

        _listScratchRenumberedBatch.clear();
        if ( bReorder )
            reorderOpaqueBatches(); // `listBatch` · `listOrderSlot` 은 여기서 무효다

        // 4) 움직인 칸(들고 나지 않은 더티)은 제자리 갱신, 투명 꼬리는 새 차례 뒤에 다시 방출한다(불투명 차례 수가 바뀌었을 수 있다).
        //    false 면 표가 어긋났다 — 다시 나누기가 처음부터 쓴다(위에서 쓴 칸 · 차례는 전체 방출이 덮는다).
        const GPUBatchMemberFlag* const pMemberFlag = _membershipPatch.getFlags().data();
        if ( bSweepAll )
        {
            // 꼬리도 같은 병렬 구간에서 다시 방출한다. 발행본보다 뒤에 붙은 칸은 모두 드나든 칸이거나 구멍이라 발행본 길이만 돈다. 발행본의 배치 번호로 투명 칸을 가르므로 새 배치를 붙이기 전의 불투명 배치 수를 넘긴다.
            if ( refreshAllInstancesParallel( listPrevious, listPrevious.size(), true, opaqueBatchCount, bTooManyRuns, pMemberFlag ) == false )
                return false;
        }
        else
        {
            if ( refreshDirtyInstances( listPrevious, listPendingJob.size(), bTooManyRuns, pMemberFlag ) == false )
                return false;
            // 꼬리 재방출이 투명 칸의 회전 수를 다시 센다 — 지금 든 몫을 먼저 뺀다. 드나든 칸은 2 가 이미 셌다.
            for ( const uint32 candidateIndex : _listBuiltTransparentIndex )
            {
                const bool bHasSpinSeed = candidateIndex < listPendingJob.size() && pMemberFlag[candidateIndex] == GPUBatchMemberFlag::None && listPendingJob[candidateIndex]._spinSeed != 0u;
                if ( bHasSpinSeed && _snapshot._spinInstanceCount > 0u )
                    --_snapshot._spinInstanceCount;
            }
            rebuildTransparentTail();
        }
        writeRenumberedBatchMembers( bTooManyRuns ); // 위 갱신이 발행본의 옛 배치 번호를 베끼므로 그 뒤에 쓴다. 꼬리는 투명 칸만 써서 겹치지 않는다
        appendTransparentTailRun( listPrevious, bTooManyRuns );
        if ( bTooManyRuns )
        {
            _snapshot._listDirtyInstanceRange.clear();
            _snapshot._bAllInstancesDirty = SW_TRUE;
        }
        // 분할 테이블(정렬된 항목)은 이제 배치와 어긋난다 — 다음 다시 나누기 · 메시 바꾸기가 먼저 다시 짓는다.
        _bPartitionStale = SW_TRUE;
        _materialRegistry.markBatchElements( _snapshot.getAllBatches(), _batchElementTable.getBatchRanges(), _batchElementTable.getElementIndices() );
        SW_PROFILE_COUNT( "GT.GPUScene.build.patchEnter", _membershipPatch.getEntries().size() );
        SW_PROFILE_COUNT( "GT.GPUScene.build.patchLeave", _listMembershipLeave.size() );
        SW_PROFILE_COUNT( "GT.GPUScene.build.patchNewBatch", freshBatchCount );
        return true;
    }

    void GPUSceneBuilder::updateTransparentMembers()
    {
        if ( _listScratchTransparentIndex.empty() == false && _listMembershipLeave.empty() == false )
        {
            _listScratchDirtySlot = _listMembershipLeave;
            VectorUtil::sort( _listScratchDirtySlot );
            VectorUtil::removeIf( _listScratchTransparentIndex, [this]( uint32 slot )
            { return std::binary_search( _listScratchDirtySlot.begin(), _listScratchDirtySlot.end(), slot ); } );
        }
        for ( const uint32 slot : _listMembershipEnter )
        {
            if ( isCandidateIncluded( slot ) && _listScratchCandidate[slot].isTransparent() )
                _listScratchTransparentIndex.push_back( slot );
        }
    }

    void GPUSceneBuilder::reorderOpaqueBatches()
    {
        SW_PROFILE_SCOPE( "GT.GPUScene.build.reorderBatches" );
        // shortcut: 배치 전부를 정렬한다(배치 수 B 의 B log B, 인스턴스 수와 무관하다). 배치가 수천이고 매 프레임 드나드는 장면이 생기면 옮긴 배치만 이진 탐색으로 끼운다.
        const uint32                               batchCount    = _snapshot.getOpaqueBatchCount();
        const vector<uint32>&                      listOrderSlot = _instanceOrder.getSlots();
        const vector_reference<const GPUMeshBatch> listOldBatch  = _snapshot.getOpaqueBatches();
        bool                                       bRebuildList  = false; // 빈 배치를 버리거나 새 LOD 그룹에 단계 배치를 붙여야 한다
        _mapScratchFirstSlot.clear();
        _listScratchBatchOrder.clear();
        _listScratchBatchEntry.clear();
        _listScratchBatchEntry.resize( batchCount );
        for ( uint32 batchIndex = 0; batchIndex < batchCount; ++batchIndex )
        {
            const GPUMeshBatch& batch = listOldBatch[batchIndex];
            const SortKey&      key   = _opaqueBatchKey[batchIndex];
            if ( batch._instanceCount == 0u )
            {
                bRebuildList = bRebuildList || key._pMesh != nullptr; // 메시가 널인 키는 LOD 단계 배치라 원래 비어 있다
                continue;
            }
            const bool bLevelsFollow = batchIndex + 1u < batchCount && _opaqueBatchKey[batchIndex + 1u]._pMesh == nullptr;
            bRebuildList             = bRebuildList || ( batch._lodLevelCount > 1u && bLevelsFollow == false );
            // 배치 안은 칸 순이라 첫 구성원이 그 키를 쓴 가장 작은 칸이다.
            const uint32 firstSlot = listOrderSlot[batch._instanceBase];
            for ( const void* pAddress : { static_cast<const void*>( key._pMaterial ), static_cast<const void*>( key._pMesh ), static_cast<const void*>( key._pInstance ) } )
            {
                uint32& addressFirstSlot = _mapScratchFirstSlot.try_emplace( pAddress, firstSlot ).first->second;
                addressFirstSlot         = MathUtil::min( addressFirstSlot, firstSlot );
            }
            _listScratchBatchEntry[batchIndex]._key         = key;
            _listScratchBatchEntry[batchIndex]._sourceIndex = firstSlot;
            _listScratchBatchOrder.push_back( batchIndex );
        }
        for ( const uint32 batchIndex : _listScratchBatchOrder )
        {
            SortEntry& entry    = _listScratchBatchEntry[batchIndex];
            entry._materialRank = _mapScratchFirstSlot.find( entry._key._pMaterial )->second;
            entry._meshRank     = _mapScratchFirstSlot.find( entry._key._pMesh )->second;
            entry._instanceRank = _mapScratchFirstSlot.find( entry._key._pInstance )->second;
        }
        const SortEntry* const pEntry = _listScratchBatchEntry.data();
        VectorUtil::sort( _listScratchBatchOrder, [pEntry]( uint32 batchA, uint32 batchB )
        { return SortEntry::isDrawnBefore( pEntry[batchA], pEntry[batchB] ); } );
        _uniqueRankTieAddress.clear();
        for ( size_t orderIndex = 1; orderIndex < _listScratchBatchOrder.size(); ++orderIndex )
        {
            appendRankTieAddress( pEntry[_listScratchBatchOrder[orderIndex - 1]]._key, pEntry[_listScratchBatchOrder[orderIndex]]._key );
        }
        if ( bRebuildList == false && std::is_sorted( _listScratchBatchOrder.begin(), _listScratchBatchOrder.end() ) )
            return; // 차례가 그대로다

        // 배치 · 키 · 원소 구간 · 차례 목록을 새 차례로 함께 옮긴다.
        vector_reference<GPUMeshBatch> listMutableBatch = _snapshot.getMutableBatches();
        _listScratchMovedBatch.clear();
        for ( const uint32 batchIndex : _listScratchBatchOrder )
        {
            _listScratchMovedBatch.push_back( std::move( listMutableBatch[batchIndex] ) );
        }
        _snapshot.clearBatches();
        _opaqueBatchKey.clear();
        std::swap( _batchElementTable, _scratchElementTable );
        _batchElementTable.clear();
        _listScratchOrderChanged.clear();
        _listScratchOrderSlot.clear();
        _listScratchOrderSlot.reserve( listOrderSlot.size() );
        for ( size_t orderIndex = 0; orderIndex < _listScratchBatchOrder.size(); ++orderIndex )
        {
            const uint32  oldBatchIndex = _listScratchBatchOrder[orderIndex];
            const uint32  newBatchIndex = static_cast<uint32>( _snapshot.getAllBatches().size() );
            GPUMeshBatch& batch         = _listScratchMovedBatch[orderIndex];
            const uint32  instanceBase  = static_cast<uint32>( _listScratchOrderSlot.size() );
            const auto    itOldBegin    = listOrderSlot.begin() + batch._instanceBase;
            _listScratchOrderSlot.insert( _listScratchOrderSlot.end(), itOldBegin, itOldBegin + batch._instanceCount );
            if ( instanceBase != batch._instanceBase )
                GPUInstanceDirtyRange::appendMerged( _listScratchOrderChanged, instanceBase, batch._instanceCount );
            if ( newBatchIndex != oldBatchIndex )
                _listScratchRenumberedBatch.push_back( newBatchIndex );
            batch._instanceBase    = instanceBase;
            batch._visibleBase     = _snapshot.getNextVisibleBase();
            batch._visibleCapacity = batch._instanceCount;
            _batchElementTable.appendBatchFrom( _scratchElementTable, oldBatchIndex );
            appendBatchGroup( std::move( batch ) );
            _opaqueBatchKey.appendHead( pEntry[oldBatchIndex]._key, _snapshot.getAllBatches().size() );
        }
        _listScratchMovedBatch.clear();
        _instanceOrder.replace( _listScratchOrderSlot, _listScratchOrderChanged );
        SW_PROFILE_COUNT( "GT.GPUScene.build.renumberedBatches", _listScratchRenumberedBatch.size() );
    }

    void GPUSceneBuilder::writeRenumberedBatchMembers( bool& inoutbTooManyRuns )
    {
        if ( _listScratchRenumberedBatch.empty() )
            return;
        vector<GPUInstance>&        listPendingJob = allocateInstanceWriteSlot();
        const vector<uint32>&       listOrderSlot  = _instanceOrder.getSlots();
        const vector<GPUMeshBatch>& listBatch      = _snapshot.getAllBatches();
        for ( const uint32 batchIndex : _listScratchRenumberedBatch )
        {
            const GPUMeshBatch& batch = listBatch[batchIndex];
            for ( uint32 order = batch._instanceBase; order < batch._instanceBase + batch._instanceCount; ++order )
            {
                const uint32 slot     = listOrderSlot[order];
                GPUInstance& instance = listPendingJob[slot];
                if ( instance._meshBatchIndex == GPUSceneSlotBuffer::kHoleBatchIndex )
                    continue; // 원소를 못 받은 칸은 구멍으로 둔다
                instance._meshBatchIndex = batchIndex;
            }
            // 구멍인 칸이 섞여도 된다. 받는 쪽은 같은 내용을 다시 올릴 뿐이다.
            appendDirtySlots( span<const uint32>( listOrderSlot.data() + batch._instanceBase, batch._instanceCount ), inoutbTooManyRuns );
        }
    }

    uint32 GPUSceneBuilder::makeInstanceFlags( const PrimitiveRenderFlags& renderFlags )
    {
        // 채널 밖 비트는 어느 빛과도 겹칠 수 없다. 조용히 빛을 잃지 않게 알리고 버린다(빛 쪽은 LightComponent 가 같은 범위로 거절한다).
        if ( ( renderFlags._lightingChannels & ~shaderslot::kLightingChannelAllMask ) != 0u )
        {
            SW_LOG_ERROR_ONCE_ID( "PrimitiveRenderFlags.LightingChannelOutOfRange", "Primitive lighting channels 0x%x use bits outside the channel mask 0x%x the deferred G-buffer carries - the extra bits are dropped",
                                  renderFlags._lightingChannels, shaderslot::kLightingChannelAllMask );
        }
        return GPUInstance::makeFlags( renderFlags._bRenderInMainPass, renderFlags._bCastShadow, renderFlags._bRenderInCapture, renderFlags._renderLayerMask, renderFlags._lightingChannels );
    }

    GPUSceneBuilder::CandidateFillResult GPUSceneBuilder::fillCandidateFromPrimitive( MeshComponent* pMeshComp, Scene* pScene, DrawCandidate& candidate )
    {
        if ( pMeshComp == nullptr || pMeshComp->isVisible() == false )
            return CandidateFillResult::Excluded;
        // 등장 비율 0 은 아직(또는 이제) 보이지 않는다 — 애니메이션을 기다리는 캐릭터, 다 사라진 메시(`MeshComponent::getFadeAlpha`).
        if ( pMeshComp->getFadeAlpha() <= 0.0f )
            return CandidateFillResult::Excluded;
        // 컴포넌트를 꺼도 빠진다(`isActive` 는 자기 비트와 소유 오브젝트의 계층 활성을 함께 본다).
        // 소유 오브젝트만 보면 빛은 컴포넌트를 끄면 꺼지는데 메시는 그대로 그려진다.
        const bool bExcludedMeshComponent = pMeshComp->isActiveInHierarchy() == false || pMeshComp->getOwner().isRenderHidden();
        if ( bExcludedMeshComponent )
            return CandidateFillResult::Excluded;
        Mesh* pMesh = pMeshComp->getDrawMesh().get(); // 대리 그림(임포스터)이면 카드 메시다
        if ( pMesh == nullptr || pMesh->getVertexCount() == 0 )
            return CandidateFillResult::Excluded;
        // 3인칭의 1인칭 전용 구간(VRM firstPerson) — 후보가 아니다. 1인칭의 머리는 후보에 남고 주 화면 깃발만 끈다(아래).
        if ( pMeshComp->isVisibleInCurrentPerson() == false )
            return CandidateFillResult::Excluded;
        // 그릴 구간 — 구간 이름이 메시에 없으면 그리지 않는다(컴포넌트가 오류를 남긴다). 이름이 없으면 메시 전체(수 0).
        if ( pMeshComp->tryGetDrawSection( candidate._sectionFirstIndex, candidate._sectionIndexCount ) == false )
            return CandidateFillResult::Excluded;

        // 경계는 컴포넌트와 같은 규칙이다(`MeshComponent::tryGetWorldBounds`). 메시 반지름에 월드의 최대 축 스케일을 곱한다. 반지름을
        // 그대로 싣으면 부모나 자기 스케일로 키운 메시가 화면에 있는데도 절두체 컬링에 잘린다.
        const float4x4 world             = pMeshComp->getWorldMatrix();
        candidate._world                 = world;
        candidate._localBoundsCenter     = pMeshComp->getLocalBoundsCenter();
        candidate._boundsCenter          = float3::transform( candidate._localBoundsCenter, world );
        candidate._localBoundsRadius     = pMeshComp->getBoundsRadius();
        candidate._boundsRadius          = candidate._localBoundsRadius * world.getMaximumAxisLength();
        candidate._bReverseCulling       = GPUSceneBuilderInternal::computeReverseCulling( world );
        candidate._bStaticShadowCaster   = pMeshComp->isStatic() ? SW_TRUE : SW_FALSE;
        candidate._spinSeed              = pMeshComp->getGPUSpinSeed();
        candidate._sprite                = GPUSpriteInstanceData::make( pMeshComp->getSpriteFrame() ); // 담는 법은 렌더러가 안다
        candidate._customData            = pMeshComp->getInstanceCustomData();
        candidate._highlight             = GPUInstanceHighlight::pack( pMeshComp->getHighlight() ); // 담는 법은 렌더러가 안다
        candidate._skinSlot              = pMeshComp->getSkinSlot();
        candidate._motionKey             = pMeshComp->getMotionHistoryKey();
        candidate._vertexAnimationPhase  = pMeshComp->getVertexAnimationPhase();
        candidate._appearance            = pMeshComp->getFadeAlpha();
        candidate._cameraFade            = GPUSceneBuilderInternal::packCameraFade( pMeshComp->getCameraFade() );
        candidate._sortKey               = pMeshComp->getSortKey();
        PrimitiveRenderFlags renderFlags = pMeshComp->getRenderFlags();
        if ( pMeshComp->isHiddenFromMainView() )
        {
            renderFlags._bRenderInMainPass = false; // 1인칭의 머리 · 몸의 무기 — 캡처 패스는 그대로 그린다
            renderFlags._bCastShadow       = renderFlags._bCastShadow && pMeshComp->castsHiddenShadow();
        }
        candidate._instanceFlags = makeInstanceFlags( renderFlags );
        // 소유권을 싣는다. RT 가 upload() 에서 역참조한다. 스냅샷은 머티리얼과 인스턴스의 소유권도
        // 함께 싣는다(렌더 스레드가 패킷을 다 쓸 때까지 살아 있어야 한다). 세 줄 모두 **원시 포인터로
        // 먼저 비교**한다. 같으면 대입하지 않아 참조 카운트를 건드리지 않는다.
        if ( candidate._mesh.get() != pMesh )
            candidate._mesh = pMeshComp->getDrawMesh();
        const shared_ptr<MaterialInstance>& drawInstance = pMeshComp->getDrawMaterialInstance();
        if ( candidate._instance.get() != drawInstance.get() )
            candidate._instance = drawInstance;
        // 스프라이트는 대신 그리지 않는다 — 알파로 모양을 내는 사각형이라 불투명 기본 머티리얼이면 판이 번쩍인다.
        const bool                bSprite      = pMeshComp->getSpriteFrame() != InstanceSpriteFrame{};
        const CandidateFillResult materialFill = fillCandidateMaterial( candidate, pMeshComp->getDrawMaterial(), pScene, bSprite == false );
        if ( isDrawn( materialFill ) == false )
            return materialFill;
        applyGPULODGroup( candidate );
        // 퍼뮤테이션 해시는 여기서 구하지 않는다. 호출하는 쪽이 게임 스레드에서 기록한다(`assignPermutationHash`).
        // 머티리얼의 해시 게터는 더티 플래그를 보고 캐시를 다시 만드는 지연 계산이라, 같은 머티리얼을
        // 나눠 쓰는 프리미티브들을 워커 여럿이 동시에 채우면 그 캐시를 동시에 고쳐 쓰게 된다.
        return materialFill;
    }

    GPUSceneBuilder::CandidateFillResult GPUSceneBuilder::fillCandidateFromInstanceEntry( const PrimitiveInstanceEntry& entry, Scene* pScene, DrawCandidate& candidate )
    {
        const MeshInstanceBatch* pBatch            = entry._pBatch;
        const bool               bHiddenBatchEntry = pBatch == nullptr || pBatch->isVisible() == false || entry._index >= pBatch->getCount();
        if ( bHiddenBatchEntry )
            return CandidateFillResult::Excluded;
        // 항목 하나만 숨길 수 있다(데미지 숫자의 남는 자릿수, 길이 0인 HP 바 구간, 메시 입자의 죽은 칸). 실릴지가 바뀌면 부분 수집이 그 칸만 들이거나 뺀다.
        if ( pBatch->isEntryVisible( entry._index ) == false )
            return CandidateFillResult::Excluded;
        // 배치를 가진 컴포넌트를 끄면(자기 비트나 소유 오브젝트의 계층 활성) 빠진다. `fillCandidateFromPrimitive` 와 같은 규칙이다.
        const Component* pOwnerComponent = pBatch->getOwnerComponent();
        const bool       bOwnerHidden    = pOwnerComponent != nullptr && ( pOwnerComponent->isActiveInHierarchy() == false ||
                                                                           pOwnerComponent->getOwner().isRenderHidden() );
        if ( bOwnerHidden )
            return CandidateFillResult::Excluded;
        Mesh* pMesh = pBatch->getRawMesh();
        if ( pMesh == nullptr || pMesh->getVertexCount() == 0 )
            return CandidateFillResult::Excluded;
        // 그릴 구간 — 이름이 메시에 없으면 그리지 않는다(메시 컴포넌트의 `tryGetDrawSection` 과 같은 규칙). 이름이 없으면 메시 전체(수 0).
        // 후보 배열은 지난 프레임 값 위에 덮어쓰므로 늘 기록한다.
        candidate._sectionFirstIndex = 0;
        candidate._sectionIndexCount = 0;
        if ( pBatch->getDrawSection().empty() == false )
        {
            const optional<uint32> sectionIndex = pMesh->findSectionIndex( pBatch->getDrawSection() );
            if ( sectionIndex.has_value() == false )
                return CandidateFillResult::Excluded;
            const MeshSection& section   = pMesh->getSections()[*sectionIndex];
            candidate._sectionFirstIndex = section._firstIndex;
            candidate._sectionIndexCount = section._indexCount;
            if ( section._indexCount == 0 )
                return CandidateFillResult::Excluded; // 빈 구간 — (0, 0) 은 "메시 전체" 라 넘기면 안 된다
        }
        const MeshInstanceBatch::Entry& item = pBatch->getEntry( entry._index );
        candidate._world                     = item._world;
        candidate._localBoundsCenter         = float3{}; // 배치 항목의 반지름은 부르는 쪽이 원점 기준으로 준다(`MeshInstanceBatch::setLocalBoundsRadius`)
        candidate._boundsCenter              = item._world.getTranslation();
        candidate._localBoundsRadius         = item._localBoundsRadius;
        candidate._boundsRadius              = item._localBoundsRadius * item._world.getMaximumAxisLength();
        candidate._bReverseCulling           = GPUSceneBuilderInternal::computeReverseCulling( item._world );
        candidate._bStaticShadowCaster       = SW_FALSE; // 인스턴스 배치 항목(식생 · UI)은 움직이는 것으로 본다 — 그림자 캐시에 들지 않는다
        candidate._spinSeed                  = item._spinSeed;
        candidate._sprite                    = GPUSpriteInstanceData::make( item._sprite );
        candidate._customData                = item._customData;
        candidate._highlight                 = 0;                               // 인스턴스 배치 항목(데미지 숫자 · HP 바)은 강조하지 않는다
        candidate._skinSlot                  = constant::InvalidIndex::kUint32; // 인스턴스 배치 항목은 스키닝하지 않는다
        candidate._motionKey                 = 0;                               // 항목은 기록이 없다 — 정지 식생 · UI 라 속도는 카메라 움직임뿐(GPU 가 쓰는 메시 입자도 같다)
        candidate._vertexAnimationPhase      = 0.0f;
        candidate._appearance                = 1.0f; // 인스턴스 배치(식생 · UI)는 등장하지 않는다
        candidate._cameraFade                = 0u;   // 카메라 가림은 오브젝트의 메시 컴포넌트에 준다(묶은 인스턴스 하나만 흐릴 수 없다)
        candidate._sortKey                   = pBatch->getSortKey();
        candidate._instanceFlags             = makeInstanceFlags( pBatch->getRenderFlags() ); // 든 컴포넌트(지형 · 식생 · 물 · 인스턴스 메시)의 값
        // 메시 컴포넌트 버전과 같은 규칙이다. 원시 포인터로 먼저 비교하고, 다르면 소유권을 싣는다.
        if ( candidate._mesh.get() != pMesh )
            candidate._mesh = pBatch->getMesh();
        if ( candidate._instance.get() != pBatch->getRawMaterialInstance() )
            candidate._instance = pBatch->getMaterialInstance();
        // 배치(식생 잎 · 데미지 숫자 · HP 바 · 입자)는 알파로 모양을 내는 것이 많아 대신 그리지 않는다.
        const CandidateFillResult materialFill = fillCandidateMaterial( candidate, pBatch->getMaterial(), pScene, false );
        if ( materialFill != CandidateFillResult::Included )
            return materialFill;
        applyGPULODGroup( candidate ); // LOD 를 가진 메시의 인스턴스 배치(식생)도 그룹이다 — 항목마다 컬링이 단계를 고른다
        return CandidateFillResult::Included;
    }

#if defined( SW_DO_CHECKS )
    void GPUSceneBuilder::collectMainViewDraws( Scene& scene, bool bMergeAcrossMaterials, vector<SceneDrawRecord>& outListDraw )
    {
        outListDraw.clear();
        const GameObjectManager* const pObjects = Scene::findObjectManager( &scene );
        if ( pObjects == nullptr )
            return;
        const unique_ptr<GPUSceneBuilder> pBuilder = make_unique<GPUSceneBuilder>();
        pBuilder->_bMergeAcrossMaterials           = bMergeAcrossMaterials ? SW_TRUE : SW_FALSE;
        DrawCandidate candidate{};
        const auto    record = [&]( CandidateFillResult fill, uint64 objectID )
        {
            if ( isDrawn( fill ) == false || ( candidate._instanceFlags & static_cast<uint32>( GPUInstance::Flag::MainPass ) ) == 0u )
                return;
            pBuilder->assignPermutationHash( candidate );
            const uint32 indexCount = candidate._sectionIndexCount != 0 ? candidate._sectionIndexCount : candidate._mesh->getIndexCount();
            outListDraw.push_back( SceneDrawRecord{ objectID, pBuilder->makeOpaqueSortKey( candidate ).computeHash(), indexCount / 3u } );
        };
        const PrimitiveRegistry& primitives = pObjects->getPrimitiveRegistry();
        for ( MeshComponent* const pMesh : primitives.getAll() )
        {
            if ( pMesh != nullptr )
                record( pBuilder->fillCandidateFromPrimitive( pMesh, &scene, candidate ), pMesh->getOwner().getObjectID() );
        }
        for ( const PrimitiveInstanceEntry& entry : primitives.getInstanceEntries() )
        {
            const Component* const pOwner = entry._pBatch != nullptr ? entry._pBatch->getOwnerComponent() : nullptr;
            record( pBuilder->fillCandidateFromInstanceEntry( entry, &scene, candidate ), pOwner != nullptr ? pOwner->getOwner().getObjectID() : 0u );
        }
    }
#endif

    void GPUSceneBuilder::applyGPULODGroup( DrawCandidate& candidate ) const
    {
        // 후보 배열은 지난 프레임 값 위에 덮어쓰므로 늘 기록한다(빈 토큰도 값이다).
        candidate._lodContentID.reset();
        candidate._bLODDither = SW_FALSE;
        const Mesh* pMesh     = candidate._mesh.get();
        if ( _bGPULODActive == SW_FALSE || pMesh == nullptr )
            return;
        // 불투명 메시만이다 — 투명은 정렬이 배치 안 인스턴스 번호 순서(`instance_sort.hlsl`)라 단계 배치로 나누면 단계 사이 블렌딩 순서가 깨지고 디더 대상도 아니다.
        // 스킨 칸 · 구간 메시는 컴포넌트가 고른 단계를 그린다(`MeshLODSubsystem::isGPUSelectable` — CPU 선택과 같은 규칙). LOD 를 가진 메시에 VAT 는 없다(`Mesh::setLODs` 가 거절한다).
        const uint32 levelCount     = pMesh->getLODCount();
        const bool   bGroupableMesh = 1 < levelCount && levelCount <= kGPULODMaxLevels && MeshLODSubsystem::isGPUSelectable( *pMesh, candidate._skinSlot );
        const bool   bOpaque        = candidate.isTransparent() == false;
        if ( bGroupableMesh == false || bOpaque == false )
            return;
        candidate._lodContentID      = pMesh->getContentID();
        candidate._bLODDither        = _snapshot._lodCrossfade > Duration::zero() ? SW_TRUE : SW_FALSE;
        candidate._sectionFirstIndex = 0; // 단계 0 = 메시 전체. 낮은 단계는 컬링이 고른다
        candidate._sectionIndexCount = 0;
    }

    void GPUSceneBuilder::setGPUInstanceLODCrossfadeSeconds( Duration fadeTime )
    {
        const Duration value = fadeTime > Duration::zero() ? fadeTime : Duration::zero();
        if ( _snapshot._lodCrossfade == value )
            return;
        _snapshot._lodCrossfade = value;
        invalidateBuildCache(); // 디더 변형 여부가 퍼뮤테이션 해시(배치 키)를 바꾼다
    }

    void GPUSceneBuilder::setGPUInstanceLODEnabled( bool bEnabled )
    {
        const uint8 value = bEnabled ? SW_TRUE : SW_FALSE;
        if ( _bGPUInstanceLODEnabled == value )
            return;
        _bGPUInstanceLODEnabled = value;
        invalidateBuildCache(); // 그룹 여부가 배치 키(`_lodContentID`)를 바꾼다
    }

    GPUSceneBuilder::CandidateFillResult GPUSceneBuilder::fillCandidateMaterial( DrawCandidate& candidate, Material* pMaterial, Scene* pScene, bool bAllowStandIn )
    {
        Material* const pSceneMaterial = pScene->getMaterial();
        pMaterial                      = Material::resolveDrawMaterial( pMaterial, candidate._instance.get(), pSceneMaterial ); // 복셀러와 같은 한 벌
        // 초기화가 끝나지 않은 머티리얼로는 그리지 않는다. 읽는 중이면 씬 기본 머티리얼로 대신 그리고(언리얼의 기본 머티리얼), 실패했으면 싣지 않는다 — `Failed` 의 오류는
        // 초기화한 쪽(`MaterialCache::initializePending`)이 한 번 남겼다. 어느 쪽이든 다음 빌드에 그 칸만 다시 본다(`_listMaterialPendingSlot`) — 초기화는 씬에 신호를 남기지 않는다.
        CandidateFillResult fill = CandidateFillResult::Included;
        if ( pMaterial != nullptr && pMaterial->getInitState() != AsyncLoadState::Ready )
        {
            const bool bStandInReady = pSceneMaterial != nullptr && pSceneMaterial->getInitState() == AsyncLoadState::Ready;
            const bool bLoading      = pMaterial->getInitState() == AsyncLoadState::Pending;
            const bool bStandIn      = bAllowStandIn && bLoading && bStandInReady;
            if ( bStandIn == false )
                return CandidateFillResult::MaterialPending;
            pMaterial = pSceneMaterial;
            candidate._instance.reset(); // 인스턴스의 바이트 · 퍼뮤테이션은 읽는 중인 부모의 것이다
            fill = CandidateFillResult::StandIn;
        }
        // 원시 포인터로 먼저 비교하고, 다르면 소유권을 싣는다. 같으면 참조 카운트를 건드리지 않는다.
        if ( candidate._material.get() != pMaterial )
            candidate._material = GPUSceneBuilderInternal::shareMaterial( pMaterial );

        // 그리기 목록(불투명 · 반투명)은 머티리얼만 정한다 — 컴포넌트에 따로 두면 두 값이 어긋난다(언리얼 · 유니티도 블렌드 모드는 머티리얼의 것이다). 머티리얼이 없으면 그리지 않는다.
        if ( candidate._material == nullptr )
            return CandidateFillResult::Excluded;
        candidate._blendMode = static_cast<uint32>( candidate._material->getBlendMode() );
        return fill;
    }

    bool GPUSceneBuilder::collectPermutationDirtySlots( uint64 sinceGeneration, uint64 untilGeneration )
    {
        _listPermutationDirtySlot.clear();
        const MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( pCache == nullptr || pCache->getPermutationLog().collectChangedOwners( sinceGeneration, untilGeneration, _listChangedOwnerScratch ) == false )
            return false;
        // 지난 빌드의 후보(최신은 `_listBuiltCandidate` — 빌드 끝에 맞바꿨다)에서 바뀐 머티리얼 · 인스턴스를 쓰는 칸만 고른다. 머티리얼이 바뀌었으면 그 인스턴스를 쓰는 칸도
        // 후보의 머티리얼이 부모라 함께 걸린다. 실리지 않은 칸(대기 · 숨김)은 실릴 때 해시를 새로 구한다.
        // shortcut: 후보를 한 번 훑는다(포인터 비교 둘 — 다시 모으기보다 훨씬 싸다). 퍼뮤테이션을 매 프레임 바꾸는 장면이 커서 드러나면 머티리얼 → 칸 역참조를 둔다.
        const vector<const void*>& listOwner = _listChangedOwnerScratch;
        const uint32               count     = static_cast<uint32>( _listBuiltCandidate.size() );
        for ( uint32 slot = 0; slot < count; ++slot )
        {
            if ( isCandidateIncluded( slot ) == false )
                continue;
            const DrawCandidate& candidate = _listBuiltCandidate[slot];
            const bool           bUses     = std::binary_search( listOwner.begin(), listOwner.end(), static_cast<const void*>( candidate._material.get() ) ) ||
                                             ( candidate._instance != nullptr &&
                                               std::binary_search( listOwner.begin(), listOwner.end(), static_cast<const void*>( candidate._instance.get() ) ) );
            if ( bUses )
                _listPermutationDirtySlot.push_back( slot );
        }
        return true;
    }

    void GPUSceneBuilder::assignPermutationHash( DrawCandidate& candidate )
    {
        // 어느 PSO 로 그릴지를 정하는 값이다. 배치 키의 일부이고, 여기서 한 번 구해 두면
        // 나누기와 정렬이 다시 구하지 않는다(투명은 원소마다 물었다).
        candidate._permutationHash = GPUMaterialRegistry::computePermutationHashFor( candidate._material.get(), candidate._instance.get(), candidate.usesFadeDither() );
    }

    void GPUSceneBuilder::fillPayloadTransform( const DrawCandidate& candidate, GPUInstance& outInstance )
    {
        outInstance._world        = candidate._world;
        outInstance._boundsCenter = candidate._boundsCenter;
        outInstance._boundsRadius = candidate._boundsRadius;
    }

    void GPUSceneBuilder::fillPayload( const DrawCandidate& candidate, GPUInstance& outInstance )
    {
        fillPayloadTransform( candidate, outInstance );
        outInstance._cameraFade = candidate._cameraFade;
        outInstance._spinSeed   = candidate._spinSeed;
        outInstance._sprite     = candidate._sprite; // 물려받은 칸만 옮긴다(GPUSpriteInstanceData 는 칸을 더하지 않는다)
        outInstance.setCustomData( candidate._customData );
        outInstance._highlight = candidate._highlight;
        outInstance._skinSlot  = candidate._skinSlot;
        outInstance.setMotionKey( candidate._motionKey );
        outInstance._vertexAnimationPhase = candidate._vertexAnimationPhase;
        outInstance._appearance           = candidate._appearance;
        outInstance._instanceFlags        = candidate._instanceFlags;
    }

    bool GPUSceneBuilder::copyCandidateTransforms( const PrimitiveRegistry& primitives )
    {
        // 행렬 하나(64바이트)와 번호 셋을 읽는 것뿐이다. 움직였다고 메시 컴포넌트, 소유 오브젝트(활성), 메시, 머티리얼이
        // 바뀌지는 않으므로 후보를 다시 채우지 않는다.
        //
        // 워커는 컨테이너를 만지지 않는다. 포인터만 넘긴다. 번호 하나가 후보 하나라(레지스트리에서 후보 테이블로 가는 대응은 단사다) 워커끼리 겹치지 않는다.
        // 읽기: 더티 목록 · 칸 표 · 트랜스폼 저장소. 쓰기: 제 후보와 제 raw 칸. 공유 쓰기: 컬 반전 표시(원자 값).
        struct TransformCopyJob
        {
            const uint32*                         _pPrimitive{ nullptr };
            const uint32*                         _pTransformSlot{ nullptr };
            const uint32*                         _pMap{ nullptr };
            DrawCandidate*                        _pCandidate{ nullptr };
            GPUInstance*                          _pRaw{ nullptr }; ///< 채운 적 없으면 nullptr(뒤에서 모두 채운다)
            const SceneTransformStorageSubsystem* _pStorage{ nullptr };
            /// @brief 컬 반전(행렬식 부호)이 바뀐 후보가 하나라도 있었는지 나타냅니다. 바뀐 워커만 한 번 씁니다. 거울 뒤집기는 드뭅니다.
            atomic<bool> _bReverseCullingChanged{ false };

            void copyRange( uint32 start, uint32 end )
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    const uint32              primitiveIndex = _pPrimitive[index];
                    const uint32              transformSlot  = _pTransformSlot[primitiveIndex];
                    const SceneTransformPage* pPage          = _pStorage->findPage( transformSlot );
                    if ( pPage == nullptr )
                        continue;
                    DrawCandidate& candidate = _pCandidate[_pMap[primitiveIndex]];
                    candidate._world         = pPage->_arrWorldMatrix[transformSlot & SceneTransformPage::kSlotMask];
                    candidate._boundsCenter  = float3::transform( candidate._localBoundsCenter, candidate._world );
                    candidate._boundsRadius  = candidate._localBoundsRadius * candidate._world.getMaximumAxisLength();
                    if ( _pRaw != nullptr )
                        fillPayloadTransform( candidate, _pRaw[_pMap[primitiveIndex]] );
                    const uint8 bReverseCulling = GPUSceneBuilderInternal::computeReverseCulling( candidate._world );
                    if ( bReverseCulling != candidate._bReverseCulling )
                    {
                        candidate._bReverseCulling = bReverseCulling;
                        _bReverseCullingChanged.store( true, std::memory_order_relaxed );
                    }
                }
            }
        };
        TransformCopyJob job{};
        job._pPrimitive     = std::as_const( _listTransformDirtyPrimitive ).data();
        job._pTransformSlot = std::as_const( primitives.getTransformSlots() ).data();
        job._pMap           = std::as_const( _listPrimitiveToCandidate ).data();
        job._pCandidate     = _listScratchCandidate.data();
        job._pRaw           = _listScratchRaw.empty() ? nullptr : _listScratchRaw.data();
        job._pStorage       = &engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>();
        EngineThreadAccess::parallelFor( static_cast<uint32>( _listTransformDirtyPrimitive.size() ), ParallelSchedule::serialBelow( kParallelTransformCopyCount ),
                                         SW_DELEGATE_METHOD( ParallelBlockDelegate, &TransformCopyJob::copyRange, &job ) );
        return job._bReverseCullingChanged.load( std::memory_order_relaxed );
    }

    void GPUSceneBuilder::moveTransformSlotsWithoutCandidate( uint32 meshCount )
    {
        // 후보가 없는 칸은 트랜스폼 목록에서 빼고 더티 목록으로 옮긴다(remove_if 는 원소마다 서술을 한 번 부른다).
        const uint32* const pCandidateOfSlot = std::as_const( _listPrimitiveToCandidate ).data();
        VectorUtil::removeIf( _listTransformDirtyPrimitive, [this, meshCount, pCandidateOfSlot]( const uint32 slot )
        {
            const uint32 candidateIndex = ( slot < meshCount ) ? pCandidateOfSlot[slot] : kInvalidCandidateIndex;
            if ( candidateIndex < _lastCandidateCount )
                return false;
            _listDirtyPrimitive.push_back( slot );
            return true;
        } );
    }

    void GPUSceneBuilder::populateFromScene( Scene* pScene, const float3& cameraPosition )
    {
        SW_PROFILE_SCOPE( "GT.GPUScene.build" );

        // 메시 쪽은 "바뀐 것 없음" · "후보 없음" 으로 일찍 끝나는 길이 여럿이다. 입자는 단계마다 움직이므로 그 뒤에 따로, 매 프레임 모은다.
        populateMeshesFromScene( pScene, cameraPosition );
        _staticShadowTracker.updateTextures( _snapshot );
        // 배치 구성을 그대로 둔 프레임(위 일찍 끝나는 길)에도 머티리얼 값은 바뀔 수 있다(에디터 편집 · 매 틱 넣는 인스턴스 값). 사본은 매 빌드 맞춘다.
        _materialRegistry.refreshMaterialBindings( _snapshot );
        const GameObjectManager* pObjects = Scene::findObjectManager( pScene );
        if ( pObjects != nullptr )
            populateParticleBatches( *pObjects, cameraPosition );
        else
            _particleSorter.clear( _snapshot._particles );
        // 팔레트 행 채우기를 위 일들과 겹쳤다. 원본은 유닛 · 군중 묶음의 배열이라 게임 스레드가 다음 단계(애니메이션 · 파괴)로 가기 전에 여기서 합류한다.
        // RT 에서 기다리면 원본을 지킬 수 없고, 원본을 복사하면 채우기만큼 든다.
        _skinPaletteCollector.finishPublish();
    }

    // 길이 유지(긴 함수 정리 기준): 수집 · 압축 · 페이로드 · 배치 단계는 이미 나뉘어 있고, 남은 본문은 단계를 고르는 결정 순서와 그 이유 주석이다.
    void GPUSceneBuilder::populateMeshesFromScene( Scene* pScene, const float3& cameraPosition )
    {
        GameObjectManager* pObjects = Scene::findObjectManager( pScene );
        if ( pObjects == nullptr )
        {
            clear();
            return;
        }

        // 여기서 움직인 프리미티브가 onWorldTransformUpdated 를 통해 스스로 더티를 기록한다.
        {
            SW_PROFILE_SCOPE( "GT.GPUScene.build.flushTransforms" );
            pObjects->flushSceneTransforms();
        }
        // 배압: 렌더 큐가 막혀 인스턴스 링의 모든 슬롯이 읽히는 중이면 이번 빌드를 미룬다. 더티는 레지스트리에 남아 다음 빌드가 받는다.
        // 슬롯을 계속 늘리면 막힌 동안 프레임마다 인스턴스 배열을 새로 잡는다.
        if ( _instanceRing.canAllocateWriteSlot() == false )
        {
            SW_LOG_WARNING_ONCE_ID( "GPUSceneBuilder.InstanceRingFull", "Every instance ring slot (%#) is still read by the render queue - the scene build waits a frame",
                                    static_cast<uint32>( GPUInstanceRing::kMaxSlotCount ) );
            return;
        }

        // GPU 인스턴스 LOD 를 쓰는지는 수집 전에 정한다(수집 워커가 읽는다). 고정 단계 · 대기 뷰 · 뷰 없음은 CPU 가 고르므로 그 프레임은 그룹을 만들지 않고,
        // 바뀌면 후보 키(`_lodContentID`)가 바뀌므로 지난 후보를 버려 전체를 다시 모은다(프리미티브는 더럽지 않아 건너뛰기가 막지 못한다).
        const uint8 gpuLODActive = ( _bGPUInstanceLODEnabled == SW_TRUE && pObjects->getSubsystem<MeshLODSubsystem>().needsCPUSelection() == false ) ? SW_TRUE : SW_FALSE;
        if ( gpuLODActive != _bGPULODActive )
        {
            _bGPULODActive = gpuLODActive;
            pObjects->getSubsystem<MeshLODSubsystem>().setGPUSelectionActive( gpuLODActive == SW_TRUE );
            invalidateBuildCache();
        }

        // 셰이더 레이아웃과 다시 올린 텍스처의 SRV 는 머티리얼이 사본을 만들 때 맞춘다(`Material::updateRenderBinding` — 매 빌드 `refreshMaterialBindings`).
        _skinPaletteCollector.collect( pObjects->getSubsystem<AnimationSubsystem>(), _snapshot );

        const PrimitiveRegistry& primitives       = pObjects->getPrimitiveRegistry();
        const uint64             layoutGeneration = primitives.getLayoutGeneration();
        MeshCollectInput         input{};
        input._pScene    = pScene;
        input._bHasCache = _listBuiltCandidate.empty() == false;
        // 칸 번호가 그대로인지는 배치 세대로 본다. 등록 · 해제는 칸을 옮기지 않고 그 칸만 더티로 올리므로(PrimitiveRegistry 의 고정 칸 · 프리리스트) 집합 세대가 올라도 부분 수집이다.
        input._bSetSame = input._bHasCache && ( layoutGeneration == _lastPrimitiveLayoutGeneration );
        // 정렬 축이 바뀌어도(직교와 원근 카메라 전환) 투명 순서가 바뀐다. 카메라가 그대로인 것으로 보지 않는다.
        const bool bCamSame = input._bHasCache && ( float3::getDistanceSquared( cameraPosition, _lastCameraPosition ) <= MathUtil::kEpsilon ) &&
                              ( float3::getDistanceSquared( _transparentSorter.getAxis(), _lastTransparentSortAxis ) <= MathUtil::kEpsilon );
        // 퍼뮤테이션은 프리미티브를 더럽히지 않는다. 머티리얼이나 인스턴스의 정적 스위치, 키워드, 멀티컴파일을
        // 바꾸면 그릴 셰이더가 달라지는데 씬에서는 아무 일도 일어나지 않은 것처럼 보인다. 세대로 가른다.
        const uint64 permutationGeneration = MaterialPermutation::getPermutationGeneration();
        input._bPermutationSame            = input._bHasCache && permutationGeneration != 0 && ( permutationGeneration == _lastPermutationGeneration ); // 0 = 모름(엔진 없음) — 같다고 보지 않는다
        // 세대가 바뀌었으면 변경 기록에서 바뀐 머티리얼 · 인스턴스를 받아 그것을 쓰는 칸만 다시 모은다(키워드 하나에 장면 전체를 다시 모으지 않는다 — 유니티는 키워드를 바꾼
        // 렌더러만 다시 배치하고, 언리얼은 그 프리미티브의 드로우 명령만 다시 캐시한다). 기록이 넘쳤거나 주인을 모르는 변경이면 예전처럼 전체 수집이다.
        // 이 칸 목록이 성립하면 수집은 부분 수집으로 갈 수 있다 — 전체 수집으로 떨어지면 `_bPermutationSame` 이 거짓이라 모든 칸의 해시를 다시 구한다.
        const bool bPermutationTargeted = input._bPermutationSame == false && input._bSetSame && permutationGeneration != 0 && _lastPermutationGeneration != 0 &&
                                          collectPermutationDirtySlots( _lastPermutationGeneration, permutationGeneration );
        const bool bPermutationLocal    = input._bPermutationSame || bPermutationTargeted;

        // 아무도 "바뀌었다" 고 말하지 않았고 카메라도 그대로면 수집 자체를 하지 않는다.
        // 바꾼 쪽이 알려 주므로 정지한 씬의 비용은 0에 수렴한다. 주의: 이 판단을 위해 모든 GameObject 의
        // Component 를 훑어 후보를 만들어 보면, 화면이 정지해 있어도 씬 크기만큼 비용이 든다.
        // 지난 수집이 초기화 전의 머티리얼 때문에 뺀 칸은, 올라갔는지 씬에 신호가 없으므로 이번에 그 칸만 다시 본다(더티로 더한다 — 예전에는 전체 수집이었고,
        // 실패한 머티리얼은 매 프레임 전체 수집을 불렀다). 언리얼이 자원이 준비되지 않은 프리미티브를 대기 목록에 두고 다시 더하는 것과 같은 자리다.
        _listMaterialRetrySlot.swap( _listMaterialPendingSlot );
        // 지난 빌드가 다시 본 칸 가운데 이제 기다리지 않는 것은 머티리얼이 준비됐다 — 발광 · 불투명 여부를 초기화 전 값으로 읽어 둔 소비자(실시간 프로브의 복셀)가 그 칸을 다시 보게 한다.
        VectorUtil::sort( _listMaterialRetrySlot );
        VectorUtil::removeIf( _listMaterialPendingSlot, [this]( uint32 slot )
        { return std::binary_search( _listMaterialRetrySlot.begin(), _listMaterialRetrySlot.end(), slot ); } );
        pObjects->getPrimitiveRegistry().markMeshChanged( _listMaterialPendingSlot );
        _listMaterialPendingSlot.clear();
        SW_PROFILE_COUNT( "GT.Material.notReadyBatches", _listMaterialRetrySlot.size() );
        const bool bNothingChanged = input._bSetSame && bCamSame && bPermutationLocal && _listPermutationDirtySlot.empty() && primitives.hasDirty() == false &&
                                     _listMaterialRetrySlot.empty();
        if ( bNothingChanged )
        {
            _lastPermutationGeneration = permutationGeneration; // 바뀐 퍼뮤테이션을 쓰는 칸이 없었다 — 다음 프레임이 같은 기록을 다시 읽지 않게
            return;
        }

        // 렌더 상태가 바뀐 것과 월드 행렬만 바뀐 것을 따로 받는다. 뒤쪽은 다시 모으지 않는다(`copyCandidateTransforms`).
        pObjects->getPrimitiveRegistry().consumeDirty( _listDirtyPrimitive, _listTransformDirtyPrimitive );
        const bool bSlotAdded = _listPermutationDirtySlot.empty() == false || ( _listMaterialRetrySlot.empty() == false && input._bSetSame );
        if ( _listPermutationDirtySlot.empty() == false )
        {
            _listDirtyPrimitive.insert( _listDirtyPrimitive.end(), _listPermutationDirtySlot.begin(), _listPermutationDirtySlot.end() );
            VectorUtil::sortUnique( _listDirtyPrimitive );
            SW_PROFILE_COUNT( "GT.GPUScene.build.permutationDirtySlots", _listPermutationDirtySlot.size() );
            _listPermutationDirtySlot.clear();
        }
        // 칸 번호가 그대로일 때만 뜻이 있다(배치 세대가 바뀌면 전체 수집이 모든 칸을 보고 대기 칸을 다시 적는다). 레지스트리 더티와 겹친 칸은 한 번만 본다.
        if ( _listMaterialRetrySlot.empty() == false && input._bSetSame )
        {
            _listDirtyPrimitive.insert( _listDirtyPrimitive.end(), _listMaterialRetrySlot.begin(), _listMaterialRetrySlot.end() );
            VectorUtil::sortUnique( _listDirtyPrimitive );
        }
        // 위에서 더한 칸이 트랜스폼 목록에도 있으면 뺀다(`consumeDirty` 와 같은 규칙 — 다시 모으면 행렬도 읽는다). 남기면 이어 붙인 더티 목록에 같은 칸이 두 번 들어, 제자리 갱신의 두 워커가 한 칸을 쓴다.
        if ( bSlotAdded )
        {
            VectorUtil::removeIf( _listTransformDirtyPrimitive, [this]( uint32 slot )
            { return std::binary_search( _listDirtyPrimitive.begin(), _listDirtyPrimitive.end(), slot ); } );
        }
        _staticShadowTracker.updatePrimitives( primitives, _listDirtyPrimitive, _listTransformDirtyPrimitive, _snapshot );

        input._pPrimitives        = &primitives;
        input._pListInstanceEntry = &primitives.getInstanceEntries();
        // 프리미티브 번호 공간은 메시 컴포넌트 뒤에 인스턴스 배치의 항목들이 이어진 것이다. 아래 전부가 이 공간을 돈다.
        input._meshCount = static_cast<uint32>( primitives.getAll().size() );
        input._slotCount = input._meshCount + static_cast<uint32>( input._pListInstanceEntry->size() );

        // 후보 배열을 비우지 않고 제자리에 덮어쓴다. `clear()` 와 `push_back` 은 원소마다
        // shared_ptr 셋의 참조 카운트를 내렸다(clear) 올린다(push_back). 프레임당 원자 연산이
        // 6N번이고, 그중 대부분이 지난 프레임과 같은 객체를 가리킨다(메시, 머티리얼, 인스턴스는
        // 물체가 움직인다고 바뀌지 않는다). 포인터가 그대로면 손대지 않는다.
        //
        // 필드는 모두 다시 채워야 한다. 비우지 않으므로 채우지 않은 필드에는 지난 프레임 값이
        // 남는다. `DrawCandidate` 에 필드를 추가하면 아래 루프에도 같이 적는다.
        if ( _listScratchCandidate.size() < input._slotCount )
            _listScratchCandidate.resize( input._slotCount );

        // 바뀐 것만 다시 모은다. 배치 세대가 그대로이면 레지스트리의 칸 번호가 그대로이므로, 지난
        // 프레임 후보를 그대로 두고 더티 프리미티브의 칸만 새로 채우면 된다(8000개 중 10개만
        // 움직인 프레임에 8000개를 모두 다시 모으면 모두 움직일 때와 같은 244µs 가 든다). 더하기 · 지우기 · 실릴지 바뀜도
        // 그 칸 하나의 일이다 — 후보 번호가 칸 번호라 다른 후보는 자리가 그대로다(언리얼 `FScene` 의 영속 칸, 유니티 GPU Resident Drawer).
        //
        // 조건이 하나라도 어긋나면 아래 전체 수집으로 떨어진다. 부분 갱신이 틀리는 것보다 느린
        // 것이 낫고, 두 경로가 같은 `fillCandidateFromPrimitive` 를 쓰므로 채우는 규칙이 갈리지 않는다.
        // 칸 수는 배치 세대가 같으면 줄지 않는다(끝에 붙은 인스턴스 항목만큼 는다) — 는 칸은 모두 더티로 오므로 부분 수집이 표를 늘려 채운다.
        const bool        bCanPartial = input._bSetSame && bPermutationLocal && _listPrimitiveToCandidate.size() <= input._slotCount &&
                                        _lastCandidateCount <= _listScratchCandidate.size() + _listBuiltCandidate.size() &&
                                        _listDirtyPrimitive.size() * 4 < input._slotCount;
        MeshCollectResult collect{};
        _listMeshSwapCandidate.clear();
        if ( bCanPartial )
            collect = collectDirtyCandidatesInPlace( input );
        if ( collect._bPartialDone == false )
            collect = collectAllCandidates( input );
        _lastCandidateCount = collect._candidateCount;

        if ( _includedCount == 0 )
        {
            clear();
            return;
        }

        // 더티 신호가 왔다고 내용이 실제로 달라졌다는 뜻은 아니다(집합 세대는 활성 토글 같은 것에도
        // 오른다). 여기서 한 번 더 확인해 헛된 재구축을 막는다. 부분 수집은 무엇이 바뀌었는지 이미 알고(그때 `_listBuiltCandidate` 는
        // 두 프레임 전 것이라 비교 대상이 될 수도 없다), 전체 수집은 워커가 슬롯마다 비교를 끝냈다 — 여기는 그 합만 읽는다.
        const bool bContentSame = collect._bContentSame && _snapshot.getInstances().empty() == false;
        if ( bContentSame && bCamSame )
        {
            // 부분 수집은 시작할 때 두 배열을 맞바꿨다. 최신 후보는 scratch 쪽이다. 기준으로 돌려놓지 않으면 다음 프레임이
            // 두 프레임 전 후보와 비교하고, 그 위의 분할 테이블이 실제 후보와 어긋난다.
            if ( collect._bPartialDone )
                _listBuiltCandidate.swap( _listScratchCandidate );
            _lastPrimitiveLayoutGeneration = layoutGeneration;
            _lastPermutationGeneration     = permutationGeneration;
            return;
        }

        // 물체가 움직이기만 했으면 배치 구성은 그대로다. 인스턴스 값만 새로 채우고, 나누기와
        // 정렬은 건너뛴다(움직이는 씬에서 이 정렬이 유일한 O(N log N) 이다).
        //
        // 이 판단은 수집이 남긴 표시의 합만 읽는다. 스코프 없이 두면 테이블에서 `build` 와 하위 항목들의 차이로만
        // 나타나 아무도 보지 않으므로 측정하는 스코프를 둔다.
        bool bBatchKeysSame = false;
        {
            SW_PROFILE_SCOPE( "GT.GPUScene.build.batchKeys" );
            // 내용이 같은데 여기 왔으면 카메라만 움직였다 — 키도 같다. 투명 꼬리만 다시 정렬하면 되므로 제자리 갱신으로 간다.
            bBatchKeysSame = bContentSame || collect._bKeysSame;
            // 메시만 바뀐 후보가 있으면 그 배치의 메시를 바꿔야 키가 그대로라고 할 수 있다. 못 바꾸면 다시 나눈다.
            // 부분 수집이 아니면 목록은 비어 있다(전체 수집은 메시가 바뀐 후보를 키 비교로 이미 갈랐다).
            const bool bTryMeshSwap = collect._bPartialDone && bBatchKeysSame && _listMeshSwapCandidate.empty() == false;
            if ( bTryMeshSwap )
                bBatchKeysSame = swapSingleInstanceBatchMeshes();
        }
        const uint32 count = static_cast<uint32>( _listScratchCandidate.size() );
        // 크기가 그대로거나 끝에 칸이 붙기만 했으면 raw 의 지난 프레임 값이 살아 있다(붙은 칸은 모두 더티라 채운다). 부분 채우기의 전제다(전체 수집은 raw 를 통째로 새로 썼다).
        const bool bRawKept = _listScratchRaw.empty() == false && _listScratchRaw.size() <= count;
        // 후보가 배치에 드나들기만 했으면 나누기(정렬)를 건너뛰고 그 배치의 구성원만 고쳐 본다. 못 고치면 `rebuildBatches` 가 나누기부터 한다.
        const bool bTryMembershipPatch = collect._bPartialDone && bBatchKeysSame == false && _bMembershipOnly != SW_FALSE &&
                                         ( _listMembershipEnter.empty() == false || _listMembershipLeave.empty() == false );
        if ( bContentSame == false )
            fillPayloadsAndPartition( collect._bPartialDone && bRawKept, bBatchKeysSame || bTryMembershipPatch );
        else
            _listScratchRaw.resize( count ); // 실리지 않는 칸만 끝에 붙은 프레임도 raw 는 칸 수만큼이다
        // 제자리 갱신은 렌더 상태와 트랜스폼을 가리지 않고 "바뀐 슬롯" 목록 하나를 본다. 채우기 뒤에 잇는다 — 트랜스폼만 바뀐 칸의 raw 는 `copyCandidateTransforms` 가 이미 썼다.
        _listDirtyPrimitive.insert( _listDirtyPrimitive.end(), _listTransformDirtyPrimitive.begin(), _listTransformDirtyPrimitive.end() );
        rebuildBatches( cameraPosition, bBatchKeysSame, collect._bPartialDone, bTryMembershipPatch );

        // scratch 를 기준 집합으로 넘기고 낡은 기준을 scratch 로 돌려받는다. 복사 없이 두 버퍼를
        // 번갈아 쓰므로 프레임당 힙 할당이 생기지 않는다.
        _listBuiltCandidate.swap( _listScratchCandidate );
        _lastCameraPosition            = cameraPosition;
        _lastTransparentSortAxis       = _transparentSorter.getAxis();
        _lastPrimitiveLayoutGeneration = layoutGeneration;
        _lastPermutationGeneration     = permutationGeneration;
        _snapshot._bCPUDirty           = SW_TRUE;

        // 내용이 바뀐 이 지점에서만 발행한다. 내용이 그대로인 프레임은 여기까지 오지 않으므로 지난 배열이 그대로 실린다.
        // 발행은 링 슬롯의 포인터를 넘기는 것이다. 복사도 옮기기도 되복사도 없다(GPUInstanceRing.h).
        SW_PROFILE_SCOPE( "GT.GPUScene.build.publish" );
        publishInstances();
    }

    GPUSceneBuilder::MeshCollectResult GPUSceneBuilder::collectDirtyCandidatesInPlace( const MeshCollectInput& input )
    {
        SW_PROFILE_SCOPE( "GT.GPUScene.build.collect" );
        const vector<MeshComponent*>&         listPrimitive     = input._pPrimitives->getAll();
        const vector<PrimitiveInstanceEntry>& listInstanceEntry = *input._pListInstanceEntry;
        MeshCollectResult                     result{};
        bool                                  bKeysSame  = true;
        bool                                  bAnyChange = false;
        // 지난 프레임 후보를 작업 공간으로 가져온다. 이중 버퍼라 scratch 는 두 프레임 전 것이다.
        _listScratchCandidate.swap( _listBuiltCandidate );
        _listMembershipEnter.clear();
        _listMembershipLeave.clear();
        _bMembershipOnly = SW_TRUE;
        bool bDone       = _listScratchCandidate.size() >= _lastCandidateCount;

        // 범위를 먼저 본다 — 표를 고치기 시작한 뒤에 되돌리면 전체 수집이 고친 표를 지난 프레임 것으로 읽는다.
        for ( const uint32 slot : _listDirtyPrimitive )
        {
            if ( slot >= input._slotCount )
                bDone = false;
        }
        if ( bDone )
        {
            moveTransformSlotsWithoutCandidate( input._meshCount );
            // 끝에 붙은 칸(새 인스턴스 배치)만큼 두 표를 늘린다. 붙은 칸은 모두 더티로 와서 아래에서 채워진다.
            if ( _listScratchCandidate.size() < input._slotCount )
                _listScratchCandidate.resize( input._slotCount );
            if ( _listPrimitiveToCandidate.size() < input._slotCount )
                _listPrimitiveToCandidate.resize( input._slotCount, kInvalidCandidateIndex );
            if ( _listSlotSerial.size() < input._slotCount )
                _listSlotSerial.resize( input._slotCount, 0u );
            // 트랜스폼 복사가 후보와 함께 raw 를 쓴다. 한 번도 채우지 않은 raw 는 빈 채로 두어 `fillPayloadsAndPartition` 이 모두 채우게 한다.
            if ( _listScratchRaw.empty() == false && _listScratchRaw.size() < input._slotCount )
                _listScratchRaw.resize( input._slotCount );
        }

        // 채우기는 칸마다 독립이고 컴포넌트 · 메시 · 머티리얼을 저마다 역참조해 이 함수에서 가장 크다. 새 후보를 칸마다의 임시 후보에 나눠 채운다(전체 수집과 같은 함수다).
        // 읽기: 레지스트리 목록 · 컴포넌트 · 씬. 쓰기: 제 임시 후보와 결과 칸. 공유 쓰기 없음.
        struct ProbeJob
        {
            GPUSceneBuilder*              _pBuilder{ nullptr };
            Scene*                        _pScene{ nullptr };
            const uint32*                 _pSlot{ nullptr };
            MeshComponent* const*         _ppPrimitive{ nullptr };
            const PrimitiveInstanceEntry* _pEntry{ nullptr };
            uint32                        _meshCount{ 0 };

            void operator()( uint32 start, uint32 end, span<DrawCandidate> outListProbe, span<CandidateFillResult> outListFill ) const
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    const uint32   slot        = _pSlot[index];
                    DrawCandidate& probe       = outListProbe[index - start];
                    outListFill[index - start] = ( slot < _meshCount ) ? _pBuilder->fillCandidateFromPrimitive( _ppPrimitive[slot], _pScene, probe )
                                                                       : _pBuilder->fillCandidateFromInstanceEntry( _pEntry[slot - _meshCount], _pScene, probe );
                }
            }
        };
        const uint32 probeCount = bDone ? static_cast<uint32>( _listDirtyPrimitive.size() ) : 0u;
        if ( _listCandidateProbe.size() < probeCount )
        {
            _listCandidateProbe.resize( probeCount );
            _listProbeFill.resize( probeCount );
        }
        const ProbeJob probeJob{ this, input._pScene, std::as_const( _listDirtyPrimitive ).data(), listPrimitive.data(), listInstanceEntry.data(), input._meshCount };
        EngineThreadAccess::parallelFor( probeCount, ParallelSchedule::byCost(), probeJob, span<DrawCandidate>( _listCandidateProbe ).subspan( 0, probeCount ),
                                         span<CandidateFillResult>( _listProbeFill ).subspan( 0, probeCount ) );

        // 반영은 직렬이다. 퍼뮤테이션 해시가 머티리얼의 지연 캐시를 고치고, 드나든 목록이 칸 순서이며, 옛 후보의 소유권(메시 · 머티리얼의 마지막 참조일 수 있다)을 게임 스레드에서 놓아야 한다.
        for ( uint32 probeIndex = 0; probeIndex < probeCount; ++probeIndex )
        {
            const uint32              slot         = _listDirtyPrimitive[probeIndex];
            DrawCandidate&            probe        = _listCandidateProbe[probeIndex];
            const CandidateFillResult fill         = _listProbeFill[probeIndex];
            const bool                bWasIncluded = isCandidateIncluded( slot );
            if ( isAwaitingMaterial( fill ) )
                _listMaterialPendingSlot.push_back( slot );
            const bool bIncluded = isDrawn( fill );
            if ( bIncluded )
                assignPermutationHash( probe );
            // 후보 번호는 칸 번호다. 실릴지가 바뀌면(더하기 · 지우기 · 숨김 토글) 그 칸만 채우거나 비우고 배치를 다시 나눈다 — 다른 후보는 자리가 그대로다.
            DrawCandidate& candidate = _listScratchCandidate[slot];
            if ( bIncluded != bWasIncluded )
            {
                bKeysSame  = false;
                bAnyChange = true;
                if ( bIncluded )
                    _listMembershipEnter.push_back( slot );
                else
                    _listMembershipLeave.push_back( slot );
                _listPrimitiveToCandidate[slot] = bIncluded ? slot : kInvalidCandidateIndex;
                if ( bIncluded )
                {
                    candidate             = std::move( probe ); // 소유권 셋의 참조 수를 올리지 않고 넘긴다
                    _listSlotSerial[slot] = readSlotSerial( input, slot );
                    ++_includedCount;
                }
                else
                {
                    candidate = DrawCandidate{}; // 지운 메시 · 머티리얼의 소유권을 여기(게임 스레드)서 놓는다
                    --_includedCount;
                }
                continue;
            }
            if ( bIncluded == false )
                continue;

            const uint32 candidateIndex = slot;
            if ( candidate.hasSameBatchKey( probe ) == false )
            {
                // 키가 바뀐 후보는 옛 배치에서 빠지고 새 키의 배치에 들어간다(구성원 고치기). 투명 꼬리로 옮기거나 꼬리에서 나오는 것도 같다.
                _listMembershipLeave.push_back( slot );
                _listMembershipEnter.push_back( slot );
                // 메시만 바뀐 불투명 후보는 배치의 메시만 바꿔 볼 수 있다(`swapSingleInstanceBatchMeshes`). 그 밖의 키 변경은 구성원을 고친다.
                const bool bMeshOnlyOpaque = candidate.hasSameBatchKeyExceptMesh( probe ) && probe.isTransparent() == false;
                if ( bMeshOnlyOpaque )
                    _listMeshSwapCandidate.push_back( candidateIndex );
                else
                    bKeysSame = false;
            }
            if ( candidate != probe )
            {
                bAnyChange = true;
                candidate  = std::move( probe ); // 이 칸에서 더 읽지 않는다
            }
            // 같은 칸을 다른 물체가 받았으면(지우고 같은 프레임에 다시 등록) 내용이 같아도 바뀐 것이다 — 칸에 묶인 GPU 상태가 다시 시작해야 한다.
            const uint32 serial = readSlotSerial( input, slot );
            if ( _listSlotSerial[slot] != serial )
            {
                bAnyChange            = true;
                _listSlotSerial[slot] = serial;
            }
        }
        // 넘기지 않은 임시 후보의 소유권도 여기(게임 스레드)서 놓는다. 남기면 메시가 다음 부분 수집까지 살고, 다음 채우기가 워커에서 놓는다.
        for ( uint32 probeIndex = 0; probeIndex < probeCount; ++probeIndex )
        {
            _listCandidateProbe[probeIndex] = DrawCandidate{};
        }

        if ( bDone && _listTransformDirtyPrimitive.empty() == false )
        {
            // 행렬식의 부호가 바뀐 후보는 배치 키가 바뀐 것이다(컬 반전). 그때는 다시 나눈다(어느 후보인지 남기지 않아 구성원 고치기를 하지 않는다).
            if ( copyCandidateTransforms( *input._pPrimitives ) )
            {
                bKeysSame        = false;
                _bMembershipOnly = SW_FALSE;
            }
            bAnyChange = true;
        }

        if ( bDone == false )
        {
            // 되돌린다. 전체 수집이 scratch 를 처음부터 채운다.
            _listScratchCandidate.swap( _listBuiltCandidate );
            return result;
        }
        result._candidateCount = _listScratchCandidate.size();
        result._bPartialDone   = true;
        result._bKeysSame      = bKeysSame;
        result._bContentSame   = bAnyChange == false;
        return result;
    }

    GPUSceneBuilder::MeshCollectResult GPUSceneBuilder::collectAllCandidates( const MeshCollectInput& input )
    {
        // 레지스트리에는 그릴 수 있는 것만 들어 있다. 타입 검사가 없다.
        //
        // 워커가 자기 슬롯에서 비교까지 끝낸다. 후보 채우기, 지난 후보와의 배치 키와 내용 비교, 퍼뮤테이션
        // 해시 재사용이 그것이다. 직렬 패스로 같은 슬롯들을 다시 지나가지 않는다. 직렬에 남는 것은 칸 표 쓰기와,
        // 머티리얼, 인스턴스, 세대 중 하나가 달라진 슬롯의 해시 기록(지연 캐시라 직렬)뿐이다.
        //
        // raw 페이로드는 여기서 쓰지 않는다. 뒤의 채우기 패스(`fillPayloadsAndPartition`)가 바뀐 칸만 골라 `byCost` 로 나눠 쓴다.
        // 수집에 합쳤을 때는 채우기가 사라진 만큼이 수집과 배치에 도로 붙었다(실측).
        SW_PROFILE_SCOPE( "GT.GPUScene.build.collect" );
        const uint32 primitiveCount = input._slotCount;
        _listCollectFlag.resize( primitiveCount );
        _listMaterialPendingSlot.clear(); // 모든 칸을 다시 보므로 대기 칸도 처음부터 적는다(되돌아 떨어진 부분 수집의 몫을 버린다)

        // 지난 프레임의 "칸에서 후보로" 테이블은 배치 세대가 같을 때만 의미가 있다(영역을 늘리면 인스턴스 항목 칸이 밀린다).
        // 테이블이 그 크기가 아니면 지난 후보와 짝을 지을 수 없으니 전부 "처음 본 것" 으로 처리한다.
        const bool bPreviousAligned = input._bHasCache && input._bSetSame && _listPrimitiveToCandidate.size() == primitiveCount;
        if ( bPreviousAligned == false )
            _listPrimitiveToCandidate.assign( primitiveCount, kInvalidCandidateIndex );

        // 워커는 컨테이너를 만지지 않는다(컨테이너 레이스 탐지기가 워커의 인덱싱을 잡는다). 출력(후보 · 표시)은 `parallelFor` 가 건넨 제 구간 조각에만 쓰고,
        // 입력과 지난 후보 배열은 읽기만 한다. const 로 꺼낸 포인터다.
        struct CollectJob
        {
            GPUSceneBuilder*              _pBuilder{ nullptr };
            Scene*                        _pScene{ nullptr };
            MeshComponent* const*         _ppPrimitive{ nullptr };
            const PrimitiveInstanceEntry* _pEntry{ nullptr };
            uint32                        _meshCount{ 0 };
            const uint32*                 _pPreviousMap{ nullptr };
            const DrawCandidate*          _pPreviousCandidate{ nullptr };
            uint32                        _previousCount{ 0 };
            bool                          _bPermutationSame{ false };

            /** @brief 칸 [start, end) 의 후보를 채우고 표시를 만듭니다. 출력 조각의 0 번이 칸 @p start 다. */
            void operator()( uint32 start, uint32 end, span<DrawCandidate> outListCandidate, span<CollectFlag> outListFlag ) const
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    DrawCandidate&            candidate = outListCandidate[index - start];
                    CollectFlag               flag      = CollectFlag::None;
                    const CandidateFillResult fill      = ( index < _meshCount ) ? _pBuilder->fillCandidateFromPrimitive( _ppPrimitive[index], _pScene, candidate )
                                                                                 : _pBuilder->fillCandidateFromInstanceEntry( _pEntry[index - _meshCount], _pScene, candidate );
                    if ( isDrawn( fill ) )
                        flag = compareWithPrevious( index, candidate );
                    if ( isAwaitingMaterial( fill ) )
                        flag = EnumUtil::setFlag( flag, CollectFlag::MaterialPending );
                    outListFlag[index - start] = flag;
                }
            }

            /** @brief 채운 후보를 지난 프레임의 같은 슬롯과 비교해 표시를 만듭니다. 셰이더가 같으면 지난 해시를 그대로 쓴다. */
            CollectFlag compareWithPrevious( uint32 index, DrawCandidate& candidate ) const
            {
                const uint32 previousIndex = ( _pPreviousMap != nullptr ) ? _pPreviousMap[index] : kInvalidCandidateIndex;
                if ( previousIndex >= _previousCount )
                    return EnumUtil::setFlag( CollectFlag::Included, CollectFlag::NeedsHashRecord );
                const DrawCandidate& previous = _pPreviousCandidate[previousIndex];
                // 해시는 (머티리얼, 인스턴스, 퍼뮤테이션 세대)의 함수다. 셋이 같으면 지난 값이 그대로 맞고,
                // 그래야 키와 내용 비교도 의미가 있다(해시가 키에 들어 있다).
                const bool bSameShader = _bPermutationSame && previous._material == candidate._material && previous._instance == candidate._instance &&
                                         previous.usesFadeDither() == candidate.usesFadeDither();
                if ( bSameShader == false )
                    return EnumUtil::setFlag( CollectFlag::Included, CollectFlag::NeedsHashRecord );
                candidate._permutationHash = previous._permutationHash;
                CollectFlag flag           = CollectFlag::Included;
                if ( candidate.hasSameBatchKey( previous ) )
                {
                    flag = EnumUtil::setFlag( flag, CollectFlag::KeySame );
                    if ( candidate == previous )
                        flag = EnumUtil::setFlag( flag, CollectFlag::ContentSame );
                }
                return flag;
            }
        };
        CollectJob job{};
        job._pBuilder           = this;
        job._pScene             = input._pScene;
        job._ppPrimitive        = input._pPrimitives->getAll().data();
        job._pEntry             = input._pListInstanceEntry->data();
        job._meshCount          = input._meshCount;
        job._pPreviousMap       = bPreviousAligned ? std::as_const( _listPrimitiveToCandidate ).data() : nullptr;
        job._pPreviousCandidate = std::as_const( _listBuiltCandidate ).data();
        job._previousCount      = static_cast<uint32>( _listBuiltCandidate.size() );
        job._bPermutationSame   = input._bPermutationSame;

        // 후보 배열은 칸 수보다 클 수 있다(제자리에 덮어쓰며 줄이지 않는다) — 앞 `primitiveCount` 칸만 출력이다.
        EngineThreadAccess::parallelFor( primitiveCount, ParallelSchedule::serialBelow( kParallelCollectPrimitiveCount ), job, span<DrawCandidate>( _listScratchCandidate ).subspan( 0, primitiveCount ),
                                         span<CollectFlag>( _listCollectFlag ) );
        return compactCollectedCandidates( input, primitiveCount, bPreviousAligned );
    }

    uint32 GPUSceneBuilder::readSlotSerial( const MeshCollectInput& input, uint32 slot )
    {
        if ( slot < input._meshCount )
        {
            const vector<uint32>& listSerial = input._pPrimitives->getPrimitiveSerials();
            return slot < listSerial.size() ? listSerial[slot] : 0u;
        }
        const uint32 entryIndex = slot - input._meshCount;
        return entryIndex < input._pListInstanceEntry->size() ? ( *input._pListInstanceEntry )[entryIndex]._serial : 0u;
    }

    GPUSceneBuilder::MeshCollectResult GPUSceneBuilder::compactCollectedCandidates( const MeshCollectInput& input, uint32 primitiveCount, bool bPreviousAligned )
    {
        // 옮기지 않는다. 후보 번호가 칸 번호라 실리지 않은 칸은 구멍으로 남는다(나누기가 건너뛴다). 그래서 다음 프레임의 부분 수집이 더하기 · 지우기를
        // 그 칸 하나로 끝낸다 — 앞으로 당기면 빠진 칸 뒤의 후보가 모두 자리를 옮겨 전체를 다시 모아야 했다.
        // "지난 프레임과 같다" 는 칸마다의 표시를 여기서 하나로 줄인다. 실렸다가 빠진 칸도 다른 것이다.
        MeshCollectResult result{};
        bool              bAllKeySame     = bPreviousAligned;
        bool              bAllContentSame = bPreviousAligned;
        size_t            includedCount   = 0;
        _listSlotSerial.resize( primitiveCount, 0u );
        for ( uint32 slot = 0; slot < primitiveCount; ++slot )
        {
            const CollectFlag flag         = _listCollectFlag[slot];
            const bool        bWasIncluded = _listPrimitiveToCandidate[slot] != kInvalidCandidateIndex; // 쓰기 전에 읽는다. 같은 테이블을 제자리에서 새로 쓴다
            if ( EnumUtil::hasAnyFlag( flag, CollectFlag::MaterialPending ) )
                _listMaterialPendingSlot.push_back( slot );
            if ( EnumUtil::hasAnyFlag( flag, CollectFlag::Included ) == false )
            {
                bAllKeySame                     = bAllKeySame && bWasIncluded == false;
                bAllContentSame                 = bAllContentSame && bWasIncluded == false;
                _listPrimitiveToCandidate[slot] = kInvalidCandidateIndex;
                // 채우다 만 칸이 든 소유권을 여기(게임 스레드)서 놓는다. 워커에서 놓으면 마지막 참조일 때 메시가 워커에서 소멸한다.
                DrawCandidate& hole            = _listScratchCandidate[slot];
                const bool     bHoldsReference = hole._mesh != nullptr || hole._material != nullptr || hole._instance != nullptr;
                if ( bHoldsReference )
                    hole = DrawCandidate{};
                continue;
            }
            // 지연 캐시를 건드리는 해시는 여기 직렬 구간에서, 달라진 칸만 기록한다.
            if ( EnumUtil::hasAnyFlag( flag, CollectFlag::NeedsHashRecord ) )
                assignPermutationHash( _listScratchCandidate[slot] );
            // 같은 칸을 다른 물체가 받았으면 내용이 같아도 바뀐 것이다(부분 수집과 같은 규칙).
            const uint32 serial             = readSlotSerial( input, slot );
            const bool   bSameSlot          = _listSlotSerial[slot] == serial;
            _listSlotSerial[slot]           = serial;
            bAllKeySame                     = bAllKeySame && bWasIncluded && EnumUtil::hasAnyFlag( flag, CollectFlag::KeySame );
            bAllContentSame                 = bAllContentSame && bWasIncluded && bSameSlot && EnumUtil::hasAnyFlag( flag, CollectFlag::ContentSame );
            _listPrimitiveToCandidate[slot] = slot;
            ++includedCount;
        }
        // 칸 수만큼 둔다. 그보다 긴 꼬리(지난 장면)는 여기서 소유권을 놓는다.
        _listScratchCandidate.resize( primitiveCount );
        _includedCount = includedCount;
        // 지난 후보 표의 길이가 다르면(칸이 붙었다) 같다고 보지 않는다.
        result._candidateCount = primitiveCount;
        result._bKeysSame      = bAllKeySame && ( primitiveCount == _listBuiltCandidate.size() );
        result._bContentSame   = bAllContentSame && ( primitiveCount == _listBuiltCandidate.size() );
        return result;
    }

    void GPUSceneBuilder::fillPayloadsAndPartition( bool bOnlyDirtySlots, bool bSkipPartition )
    {
        const uint32 count = static_cast<uint32>( _listScratchCandidate.size() );
        SW_PROFILE_SCOPE( "GT.GPUScene.build.fill" );
        // 부분 수집을 했으면 렌더 상태가 바뀐 후보만 옮긴다. raw 는 후보에서 1:1 로 나오는 값이라, 손대지
        // 않은 후보의 raw 는 지난 프레임 것이 그대로 맞다(전체 수집 프레임에는 raw 자체가
        // 새로 만들어지므로 모두 채워야 한다). 트랜스폼만 바뀐 후보는 움직이는 물체 수만큼 많다 — 행렬을 옮기는 워커가
        // 같은 자리에서 raw 까지 쓴다(`copyCandidateTransforms`).
        // 뒤따르는 제자리 갱신이 raw 를 워커에서 나눠 읽으므로 raw 도 워커가 나눠 쓴다. 칸마다 모아 둔 비용이 작으면 `byCost` 가 이 스레드에 둔다.
        // 읽기: 더티 목록 · 칸 표 · 후보 · 들어온 차례. 쓰기: 제 raw 칸(더티 목록에 같은 칸이 두 번 없고 칸과 후보는 하나씩 짝이다). 공유 쓰기 없음.
        _listScratchRaw.resize( count );
        struct FillJob
        {
            const uint32*        _pDirtySlot{ nullptr }; ///< 없으면 항목 번호가 곧 후보 번호다(전체 채우기)
            const uint32*        _pCandidateOfSlot{ nullptr };
            const DrawCandidate* _pCandidate{ nullptr };
            const uint32*        _pSerial{ nullptr };
            GPUInstance*         _pRaw{ nullptr };
            size_t               _primitiveCount{ 0 };
            size_t               _serialCount{ 0 };
            uint32               _candidateCount{ 0 };

            void operator()( uint32 start, uint32 end ) const
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    uint32 candidateIndex = index;
                    if ( _pDirtySlot != nullptr )
                        candidateIndex = _pDirtySlot[index] < _primitiveCount ? _pCandidateOfSlot[_pDirtySlot[index]] : kInvalidCandidateIndex;
                    if ( candidateIndex >= _candidateCount )
                        continue;
                    GPUInstance& raw = _pRaw[candidateIndex];
                    fillPayload( _pCandidate[candidateIndex], raw );
                    raw._slotSerial = candidateIndex < _serialCount ? _pSerial[candidateIndex] : 0u;
                }
            }
        };
        FillJob job{};
        job._pDirtySlot       = bOnlyDirtySlots ? std::as_const( _listDirtyPrimitive ).data() : nullptr;
        job._pCandidateOfSlot = std::as_const( _listPrimitiveToCandidate ).data();
        job._pCandidate       = std::as_const( _listScratchCandidate ).data();
        job._pSerial          = std::as_const( _listSlotSerial ).data();
        job._pRaw             = _listScratchRaw.data();
        job._primitiveCount   = _listPrimitiveToCandidate.size();
        job._serialCount      = _listSlotSerial.size();
        job._candidateCount   = count;
        EngineThreadAccess::parallelFor( bOnlyDirtySlots ? static_cast<uint32>( _listDirtyPrimitive.size() ) : count, ParallelSchedule::byCost(), job );

        if ( bSkipPartition == false )
        {
            SW_PROFILE_SCOPE( "GT.GPUScene.build.partition" );
            rebuildPartitionTables();
        }
    }

    void GPUSceneBuilder::rebuildBatches( const float3& cameraPosition, bool bBatchKeysSame, bool bPartialCollect, bool bTryMembershipPatch )
    {
        SW_PROFILE_SCOPE( "GT.GPUScene.build.batches" );
        if ( bTryMembershipPatch )
            updateTransparentMembers();
        sortTransparent( cameraPosition );

        // 배치 구성이 그대로면 다시 나누지 않는다. 인스턴스 값만 제자리에서 갱신한다.
        // 물체가 움직였다고 인스턴스와 배치 목록을 통째로 다시 만들면 GPUScene 빌드의 절반이 넘는다. 언리얼 GPUScene 도
        // 프리미티브가 움직였다고 자료구조를 다시 만들지는 않는다. 후보가 배치에 드나들기만 했으면 그 배치의 구성원만 고친다.
        bool bRefreshed = bBatchKeysSame && refreshInstancesInPlace( bPartialCollect );
        // 배치마다의 강조 비트는 다시 나누면 늘 다시 센다. 제자리 갱신 · 구성원 고치기는 비트가 바뀔 수 있을 때만 세운다(`refreshDirtyInstances` · `patchBatchMembership`).
        if ( bRefreshed == false && bTryMembershipPatch )
            bRefreshed = patchBatchMembership();
        if ( bRefreshed == false )
        {
            // 구성원 고치기를 해 보느라 나누기를 건너뛰었거나 지난 고치기로 분할 테이블이 낡았으면 여기서 다시 나눈다(투명 꼬리 순서도 새 표로).
            if ( bTryMembershipPatch || _bPartitionStale != SW_FALSE )
            {
                SW_PROFILE_SCOPE( "GT.GPUScene.build.partition" );
                rebuildPartitionTables();
                sortTransparent( cameraPosition );
            }
            allocateInstanceWriteSlot().clear();
            _snapshot.clearBatches();
            populateBatches();
            _bBatchHighlightStale = SW_TRUE;
        }
        {
            SW_PROFILE_SCOPE( "GT.GPUScene.build.free" );
            _materialRegistry.freeUnusedMaterialElements( _snapshot );
        }
    }

    uint8 GPUSceneBuilder::computeBatchHighlightMasks( vector_reference<const GPUMeshBatch> listOpaqueBatch, const vector<GPUInstance>& listInstance, vector<uint8>& outListMask )
    {
        outListMask.clear();
        outListMask.resize( listOpaqueBatch.size(), 0u );
        // 강조한 칸은 몇 개뿐이고 나머지는 훑기만 한다. 찾기를 워커에 나누고(읽기: 칸의 강조 값, 쓰기: 제 블록의 목록) 비트 더하기만 여기서 한다.
        constexpr uint32         kHighlightScanBlock = 4096; // 칸 하나가 몇 ns 라 블록 하나가 디스패치보다 커지는 크기
        const GPUInstance* const pInstance           = listInstance.data();
        const vector<uint32>     listHighlightedSlot = TaskSubsystem::parallelCollect<uint32>( EngineThreadAccess::findTaskPool(), static_cast<uint32>( listInstance.size() ), kHighlightScanBlock,
                                                                                               [pInstance]( uint32 slot, vector<uint32>& outListSlot )
        {
            if ( pInstance[slot]._highlight != 0u )
                outListSlot.push_back( slot );
        } );
        for ( const uint32 slot : listHighlightedSlot )
        {
            const GPUInstance& instance = pInstance[slot];
            if ( instance._meshBatchIndex < outListMask.size() )
                outListMask[instance._meshBatchIndex] = static_cast<uint8>( outListMask[instance._meshBatchIndex] | EnumUtil::bit<uint32>( GPUInstanceHighlight::getStyle( instance._highlight ) ) );
        }

        uint8  sceneMask        = 0;
        uint8  lodHeadMask      = 0;
        uint32 lodLevelsPending = 0;
        for ( size_t batchIndex = 0; batchIndex < listOpaqueBatch.size(); ++batchIndex )
        {
            const GPUMeshBatch& batch = listOpaqueBatch[batchIndex];
            if ( lodLevelsPending > 0u )
            {
                // LOD 단계 배치는 인스턴스 구간이 비어 있고 컬링이 머리의 인스턴스를 그 단계로 그린다.
                outListMask[batchIndex] = lodHeadMask;
                --lodLevelsPending;
            }
            else
            {
                lodHeadMask      = outListMask[batchIndex];
                lodLevelsPending = batch._lodLevelCount > 1u ? batch._lodLevelCount - 1u : 0u;
            }
            sceneMask = static_cast<uint8>( sceneMask | outListMask[batchIndex] );
        }
        return sceneMask;
    }

    void GPUSceneBuilder::publishInstances()
    {
        // 배치마다의 강조 비트는 강조 값 · 구성원이 바뀐 빌드만 다시 센다(매 빌드 모든 인스턴스를 훑지 않는다). 비트가 바뀐 배치가 있을 때만 배치 목록을 고친다(공유 중이면 베낀다).
        if ( _bBatchHighlightStale != SW_FALSE )
        {
            _snapshot._highlightStyleMask = computeBatchHighlightMasks( _snapshot.getOpaqueBatches(), allocateInstanceWriteSlot(), _listScratchHighlightMask );

            const vector_reference<const GPUMeshBatch> listOpaque = _snapshot.getOpaqueBatches();
            bool                                       bChanged   = false;
            for ( size_t batchIndex = 0; batchIndex < listOpaque.size() && bChanged == false; ++batchIndex )
            {
                bChanged = listOpaque[batchIndex]._highlightStyleMask != _listScratchHighlightMask[batchIndex];
            }
            if ( bChanged )
            {
                vector_reference<GPUMeshBatch> listBatch = _snapshot.getMutableBatches();
                for ( size_t batchIndex = 0; batchIndex < _listScratchHighlightMask.size(); ++batchIndex )
                {
                    listBatch[batchIndex]._highlightStyleMask = _listScratchHighlightMask[batchIndex];
                }
            }
            _bBatchHighlightStale = SW_FALSE;
        }
        _snapshot._pListInstance = _instanceRing.publish( _snapshot._bAllInstancesDirty != SW_FALSE, _snapshot._listDirtyInstanceRange );
        // 차례 → 칸 목록은 차례가 바뀐 빌드만 새로 싣는다(공유 목록 — 렌더 스레드가 포인터가 같으면 다시 올리지 않는다). 인스턴스 배열은 칸 순이라 길이가 칸 수(구멍 포함)다.
        if ( _instanceOrder.isChanged() || _snapshot._pListInstanceSlot == nullptr )
        {
            shared_ptr<vector<uint32>> pListOrder = _instanceOrderPool.allocate(); // 투명 꼬리를 다시 놓는 프레임마다 오므로 아무도 쥐지 않은 배열을 다시 쓴다
            pListOrder->assign( _instanceOrder.getSlots().begin(), _instanceOrder.getSlots().end() );
            _snapshot._pListInstanceSlotBase = std::move( _snapshot._pListInstanceSlot ); // 바뀐 구간은 이 목록 기준이다
            _instanceOrder.takeChanges( _snapshot._listDirtyOrderRange );
            _snapshot._pListInstanceSlot = std::move( pListOrder );
        }
    }

    void GPUSceneBuilder::requestGPUUploads( GPUUploadQueue& queue ) const
    {
        // 배치가 메시의 소유권을 가지고 있으므로(스냅샷 소유 규칙) 큐에 넘겨도 워커가 도는 동안 사라지지 않는다.
        for ( const GPUMeshBatch& batch : _snapshot.getAllBatches() )
        {
            // 동적 메시(예: 천)는 렌더 스레드가 스냅샷의 정점 벌(`GPUSceneSnapshot::getDynamicMeshes`)에서 올린다 — 정점 풀의 구간에, 풀을 끈 구성에서는
            // 렌더 스레드가 만드는 자기 버퍼에(`GPUScene::upload`). 게임 스레드의 업로드 큐가 만들 것은 없다.
            if ( batch._mesh != nullptr && batch._mesh->isDynamic() )
                continue;
            queue.requestMesh( batch._mesh );
        }
        // 스키닝 원본은 팔레트의 메시에서 복사한다(`GPUSkinSourcePool`). 배치의 메시와 다를 수 있어 따로 넣는다(같으면 큐가 거른다).
        for ( const GPUSkinPalette& palette : _snapshot._listSkinPalette )
        {
            queue.requestMesh( palette._mesh );
        }
    }

    void GPUSceneBuilder::StaticShadowTracker::updatePrimitives( const PrimitiveRegistry& primitives, const vector<uint32>& listDirtySlot, const vector<uint32>& listTransformDirtySlot,
                                                                 GPUSceneSnapshot& inoutSnapshot )
    {
        const vector<MeshComponent*>& listPrimitive = primitives.getAll();
        bool                          bStaticDirty  = false;
        const auto                    readStatic    = [&listPrimitive]( size_t slot ) -> const MeshComponent*
        {
            const MeshComponent* pMesh = listPrimitive[slot];
            return ( pMesh != nullptr && pMesh->isStatic() ) ? pMesh : nullptr;
        };
        // 첫 빌드 · 새 레지스트리(월드 바꾸기) · 칸 영역 늘리기 — 드물다. 모든 칸을 지난 기록과 견준다.
        if ( _layoutGeneration != primitives.getLayoutGeneration() || _listStaticPrimitive.size() != listPrimitive.size() )
        {
            _layoutGeneration = primitives.getLayoutGeneration();
            for ( size_t slot = listPrimitive.size(); slot < _listStaticPrimitive.size(); ++slot )
            {
                bStaticDirty = bStaticDirty || _listStaticPrimitive[slot] != nullptr;
            }
            _listStaticPrimitive.resize( listPrimitive.size(), nullptr );
            for ( size_t slot = 0; slot < listPrimitive.size(); ++slot )
            {
                const MeshComponent* pStatic = readStatic( slot );
                bStaticDirty                 = bStaticDirty || pStatic != _listStaticPrimitive[slot];
                _listStaticPrimitive[slot]   = pStatic;
            }
        }
        // 정적이 들어왔거나 · 바뀌었거나 · 빠진 칸이 하나라도 있으면 올린다(움직이는 투사체가 생기고 사라져도 캐시를 버리지 않는다).
        // 인스턴스 항목 칸(메시 칸 영역 밖)은 정적 그림자에 들지 않는다.
        for ( const uint32 slot : listDirtySlot )
        {
            if ( slot >= listPrimitive.size() )
                continue;
            const MeshComponent* pStatic = readStatic( slot );
            bStaticDirty                 = bStaticDirty || pStatic != nullptr || _listStaticPrimitive[slot] != nullptr;
            _listStaticPrimitive[slot]   = pStatic;
        }
        // 월드 행렬만 바뀐 칸의 정적 여부는 지난 기록 그대로다(등록 · 해제 · `setStatic` 은 상태 더티). 움직이는 물체는 만 단위라 컴포넌트를 역참조하지 않고 기록만 본다.
        const MeshComponent* const* const ppStatic    = _listStaticPrimitive.data();
        const size_t                      staticCount = _listStaticPrimitive.size();
        for ( const uint32 slot : span<const uint32>( listTransformDirtySlot ) )
        {
            if ( slot < staticCount && ppStatic[slot] != nullptr )
            {
                bStaticDirty = true;
                break;
            }
        }
        if ( bStaticDirty )
            ++inoutSnapshot._staticShadowGeneration;
    }

    void GPUSceneBuilder::StaticShadowTracker::updateTextures( GPUSceneSnapshot& inoutSnapshot )
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return; // 도구 · 테스트 — 텍스처 캐시가 없다
        const uint64 arrivalCount = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().getLoadedCount();
        if ( arrivalCount == _textureLoadedCount )
            return;
        _textureLoadedCount = arrivalCount;
        if ( inoutSnapshot.hasTextureShapedDepth() )
            ++inoutSnapshot._staticShadowGeneration;
    }

    void GPUSceneBuilder::exportCPUSnapshot( GPUSceneSnapshot& outSnapshot )
    {
        // 옮겨지는 것은 GPUSceneSnapshot 이 가진 것 모두이고 그것뿐이다. 복사다. 퍼뮤테이션 테이블은 GT 가
        // 계속 늘려 가는 기준이라 빼앗아 가면 다음 프레임의 인덱스가 0부터 다시 매겨진다.
        // 인스턴스 · 배치 · 퍼뮤테이션 목록은 공유 값이라 포인터만 옮겨 간다 — 배치는 고친 프레임에만 새 목록이 된다(`GPUSceneSnapshot::detachBatches`).
        ++_snapshot._exportSerial;
        outSnapshot          = _snapshot;
        _snapshot._bCPUDirty = SW_FALSE;
        // 동적 메시의 지금 정점 벌을 싣는다 — 배치가 그대로인 프레임에도 정점은 바뀐다. 빌더의 `_snapshot` 에는 싣지 않으므로 위 대입이 지난 벌을 비웠다.
        for ( const GPUMeshBatch& batch : outSnapshot.getAllBatches() )
        {
            const Mesh* pMesh = batch._mesh.get();
            if ( pMesh != nullptr && pMesh->isDynamic() )
                outSnapshot.addDynamicMesh( pMesh, pMesh->getDynamicVertices() );
        }
    }

    void GPUSceneBuilder::sortTransparent( const float3& cameraPosition )
    {
        if ( _listScratchTransparentIndex.size() <= 1 )
            return;
        SW_PROFILE_SCOPE( "GT.GPUScene.build.sortTransparent" );

        // 키를 한 번만 구한다. 비교 함수 안에서 거리를 다시 구하면 원소마다 raw 를 무작위로 다시 읽는다(GPUTransparentSorter.h).
        // 정렬 레이어 키 0은 "기본" 표시다. 테이블의 기본 키로 바꿔야 Default 레이어의 스프라이트와 3D 투명 물체가 한 줄에 선다.
        // 키는 `_listScratchTransparentIndex` 의 지금 순서(나누기를 다시 하지 않은 프레임이면 지난 정렬 결과)로 채운다. 정렬이 그 순서에서 출발한다.
        const uint32                   defaultSortKey   = engine::EngineScopeUtil::getSubsystem<Render2DSettings>().getDefaultSortKey();
        const size_t                   transparentCount = _listScratchTransparentIndex.size();
        const float3&                  sortAxis         = _transparentSorter.getAxis();
        vector<GPUTransparentSortKey>& listSortKey      = _transparentSorter.resizeKeys( transparentCount );
        for ( size_t sortIndex = 0; sortIndex < transparentCount; ++sortIndex )
        {
            const uint32 candidateIndex = _listScratchTransparentIndex[sortIndex];
            const uint32 sortKey        = _listScratchCandidate[candidateIndex]._sortKey;
            const uint32 sortLayer      = ( sortKey == Render2DSettings::kDefaultSortKeyPlaceholder ) ? defaultSortKey : sortKey;
            listSortKey[sortIndex] =
                GPUTransparentSorter::makeTransparentSortKey( sortLayer, _listScratchRaw[candidateIndex]._boundsCenter, cameraPosition, sortAxis, candidateIndex );
            writeCandidateDrawOrder( _listScratchCandidate[candidateIndex], listSortKey[sortIndex] );
        }
        _transparentSorter.sortKeys( _listScratchTransparentIndex );
    }

    void GPUSceneBuilder::setTransparentSortAxis( const float3& axis )
    {
        _transparentSorter.setAxis( axis );
    }

    void GPUSceneBuilder::populateParticleBatches( const GameObjectManager& objects, const float3& cameraPosition )
    {
        GPUSceneSnapshot::Particles& particles = _snapshot._particles;
        _particleSorter.clear( particles );
        SnapshotParticleSink sink{ *this, objects.getPrimitiveRegistry(), _vfxInstanceSlotPool, particles };
        objects.collectServiceParticles( sink );
        if ( particles._listBatch.empty() )
            return;
        // 메시 투명과 한 순서로 섞는다 — 배치마다 첫 인스턴스의 키와 비교해 입자를 그 앞에 끼운다(언리얼 · 유니티의 프리미티브 단위 정렬).
        fillMainBatchHeadKeys( cameraPosition, _listScratchBatchHeadKey );
        _particleSorter.sortMain( particles, vector_reference<const GPUTransparentSortKey>( _listScratchBatchHeadKey ), cameraPosition, _transparentSorter.getAxis(),
                                  engine::EngineScopeUtil::getSubsystem<Render2DSettings>().getDefaultSortKey() );
    }

    void GPUSceneBuilder::ParticleSorter::clear( GPUSceneSnapshot::Particles& outParticles )
    {
        outParticles._listBatch.clear();
        outParticles._listSlot.clear();
        outParticles._listGPUSort.clear();
        outParticles._gpuOrderCount = 0;
        outParticles._listMeshEmitter.clear();
        _listAgeOrder.clear();
        _mainGPUSortCount  = 0;
        _mainGPUOrderCount = 0;
    }

    void GPUSceneBuilder::ParticleSorter::sortMain( GPUSceneSnapshot::Particles& inoutParticles, vector_reference<const GPUTransparentSortKey> listBatchHeadKey, const float3& eye, const float3& axis,
                                                    uint32 defaultSortKey )
    {
        // 정렬한 순서로 옮겨 담고, 키의 후보 번호를 옮긴 뒤의 번호로 고친다(자리 목록이 그 번호를 싣는다).
        sortBatches( inoutParticles, eye, axis, defaultSortKey );
        _listSortedBatch.clear();
        for ( uint32 sortIndex = 0; sortIndex < static_cast<uint32>( _listKey.size() ); ++sortIndex )
        {
            GPUTransparentSortKey& key = _listKey[sortIndex];
            _listSortedBatch.push_back( std::move( inoutParticles._listBatch[key._candidateIndex] ) );
            key._candidateIndex = sortIndex;
        }
        inoutParticles._listBatch.swap( _listSortedBatch );

        GPUTransparentSorter::placeParticles( listBatchHeadKey, vector_reference<const GPUTransparentSortKey>( _listKey ), inoutParticles._listSlot );
        // 방출기 안 입자의 순서(정렬 모드가 있는 방출기만) — 주 시점의 눈과 축으로.
        _listAgeOrder.assign( inoutParticles._listBatch.size(), VFXParticleOrder{} );
        assignOrders( inoutParticles, inoutParticles._listSlot, eye, axis );
        _mainGPUSortCount  = static_cast<uint32>( inoutParticles._listGPUSort.size() );
        _mainGPUOrderCount = inoutParticles._gpuOrderCount;
    }

    void GPUSceneBuilder::ParticleSorter::truncateToMain( GPUSceneSnapshot::Particles& inoutParticles ) const
    {
        inoutParticles._listGPUSort.resize( _mainGPUSortCount );
        inoutParticles._gpuOrderCount = _mainGPUOrderCount;
    }

    vector_reference<const GPUTransparentSortKey> GPUSceneBuilder::ParticleSorter::sortBatches( const GPUSceneSnapshot::Particles& particles, const float3& eye, const float3& axis,
                                                                                                uint32 defaultSortKey )
    {
        const vector<GPUParticleBatch>& listBatch = particles._listBatch;
        _listKey.resize( listBatch.size() );
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            _listKey[batchIndex] = GPUTransparentSorter::makeTransparentSortKey( defaultSortKey, listBatch[batchIndex]._sortPosition, eye, axis, batchIndex );
        }
        VectorUtil::sort( _listKey, &GPUTransparentSorter::isDrawnBefore );
        return vector_reference<const GPUTransparentSortKey>( _listKey );
    }

    void GPUSceneBuilder::ParticleSorter::assignOrders( GPUSceneSnapshot::Particles& inoutParticles, vector<GPUTransparentParticleSlot>& inoutListSlot, const float3& eye, const float3& axis )
    {
        SW_PROFILE_SCOPE( "GT.VFX.sortParticles" );
        const vector<GPUParticleBatch>& listBatch = inoutParticles._listBatch;
        for ( GPUTransparentParticleSlot& slot : inoutListSlot )
        {
            const uint32 batchIndex = slot._particleBatchIndex;
            if ( batchIndex >= listBatch.size() || batchIndex >= _listAgeOrder.size() )
                continue;
            const GPUParticleBatch& batch = listBatch[batchIndex];
            if ( batch._sortMode == VFXSortMode::None || batch._request._pDef == nullptr )
                continue;
            // 나이 순서는 뷰와 무관하다 — 방출기마다 일 하나를 뷰들이 함께 쓴다.
            const bool bAgeOrder = batch._sortMode != VFXSortMode::ViewDepth;
            if ( bAgeOrder && _listAgeOrder[batchIndex]._first != constant::InvalidIndex::kUint32 )
            {
                slot._order = _listAgeOrder[batchIndex];
                continue;
            }
            // 구간은 풀 크기다(살아 있는 수는 GPU 만 안다 — 그리기는 간접 인자의 살아 있는 수만큼 읽는다). 로드 검사가 풀을 정렬 한도 안으로 막았다.
            const uint32           count = MathUtil::min( batch._request._pDef->_maxParticles, VFXEmitterDef::kMaxGPUSortedParticles );
            VFXGPUParticleSortJob& job   = inoutParticles._listGPUSort.emplace_back();
            job._batchIndex              = batchIndex;
            job._orderFirst              = inoutParticles._gpuOrderCount;
            job._sortMode                = batch._sortMode;
            job._eye                     = eye;
            job._axis                    = axis;
            slot._order._first           = job._orderFirst;
            slot._order._count           = count;
            inoutParticles._gpuOrderCount += count;
            if ( bAgeOrder )
                _listAgeOrder[batchIndex] = slot._order;
        }
    }

    void GPUSceneBuilder::fillMainBatchHeadKeys( const float3& cameraPosition, vector<GPUTransparentSortKey>& outListKey ) const
    {
        outListKey.clear();
        const vector<GPUInstance>*                 pListInstance = _instanceRing.getPublished();
        const vector_reference<const GPUMeshBatch> listBatch     = _snapshot.getTransparentBatches();
        if ( pListInstance == nullptr || listBatch.empty() )
            return;
        // 주 순서의 배치는 정렬된 꼬리를 차례로 자른 것이라 첫 인스턴스(`_instanceBase`)가 그 배치에서 가장 먼저 그리는 것이다. 발행본은 칸 순이라 차례 → 칸으로 읽는다.
        const uint32 instanceCount  = _instanceOrder.getCount();
        const uint32 tailBase       = MathUtil::min( _snapshot.getOpaqueInstanceCount(), instanceCount );
        const uint32 tailCount      = MathUtil::min( instanceCount - tailBase, static_cast<uint32>( _listBuiltTransparentIndex.size() ) );
        const uint32 defaultSortKey = engine::EngineScopeUtil::getSubsystem<Render2DSettings>().getDefaultSortKey();
        outListKey.resize( listBatch.size() );
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            const GPUMeshBatch& batch          = listBatch[batchIndex];
            const bool          bInsideTheTail = tailBase <= batch._instanceBase && batch._instanceBase < tailBase + tailCount;
            outListKey[batchIndex]             = bInsideTheTail ? makeTailSortKey( tailBase, batch._instanceBase - tailBase, *pListInstance, cameraPosition, _transparentSorter.getAxis(), defaultSortKey, batchIndex )
                                                                : GPUTransparentSorter::makeNoBatchHeadKey();
        }
    }

    GPUTransparentSortKey GPUSceneBuilder::makeTailSortKey( uint32 tailBase, uint32 tailIndex, const vector<GPUInstance>& listInstance, const float3& eye, const float3& axis,
                                                            uint32 defaultSortKey, uint32 orderIndex ) const
    {
        const uint32          slot   = _instanceOrder.getSlots()[tailBase + tailIndex];
        const float3          center = slot < listInstance.size() ? listInstance[slot]._boundsCenter : float3{};
        GPUTransparentSortKey key    = GPUTransparentSorter::makeTransparentSortKey( resolveTailSortLayer( tailIndex, defaultSortKey ), center, eye, axis, orderIndex );
        writeTailDrawOrder( tailIndex, key );
        return key;
    }

    void GPUSceneBuilder::writeTailDrawOrder( uint32 tailIndex, GPUTransparentSortKey& inoutKey ) const
    {
        const uint32 candidateIndex = _listBuiltTransparentIndex[tailIndex];
        if ( candidateIndex < _listBuiltCandidate.size() )
            writeCandidateDrawOrder( _listBuiltCandidate[candidateIndex], inoutKey );
    }

    void GPUSceneBuilder::writeCandidateDrawOrder( const DrawCandidate& candidate, GPUTransparentSortKey& inoutKey )
    {
        const bool bRefracts  = candidate._material != nullptr && candidate._material->usesSceneColorCopy();
        inoutKey._renderQueue = getCandidateRenderQueue( candidate );
        inoutKey._drawBand    = bRefracts ? TransparentDrawBand::ReadsSceneCopy : TransparentDrawBand::Ordinary;
    }

    int32 GPUSceneBuilder::getCandidateRenderQueue( const DrawCandidate& candidate )
    {
        return candidate._material != nullptr ? candidate._material->getRenderQueue() : 0;
    }

    uint32 GPUSceneBuilder::resolveTailSortLayer( uint32 tailIndex, uint32 defaultSortKey ) const
    {
        const uint32 candidateIndex = _listBuiltTransparentIndex[tailIndex];
        const uint32 sortKey        = candidateIndex < _listBuiltCandidate.size() ? _listBuiltCandidate[candidateIndex]._sortKey : 0u;
        return ( sortKey == Render2DSettings::kDefaultSortKeyPlaceholder ) ? defaultSortKey : sortKey;
    }

    void GPUSceneBuilder::computeViewTransparentOrders( const vector<RenderViewRequest>& listView )
    {
        _snapshot._listViewTransparentOrder.clear();
        GPUSceneSnapshot::Particles& particles = _snapshot._particles;
        _particleSorter.truncateToMain( particles );
        if ( listView.empty() )
            return;
        const vector<GPUInstance>*                 pListInstance = _instanceRing.getPublished();
        const vector_reference<const GPUMeshBatch> listBatch     = _snapshot.getTransparentBatches();
        const uint32                               instanceCount = pListInstance != nullptr ? _instanceOrder.getCount() : 0u; // 차례 수 — 발행본은 칸 순이다
        const uint32                               tailBase      = MathUtil::min( _snapshot.getOpaqueInstanceCount(), instanceCount );
        const uint32                               tailCount     = instanceCount - tailBase;
        // 꼬리는 투명 후보마다 인스턴스 하나다(`_listBuiltTransparentIndex` 순서). 어긋나면 이 프레임은 주 순서로 그린다(입자도 주 자리로).
        const bool bTailUsable = listBatch.empty() == false && tailCount != 0 && _listBuiltTransparentIndex.size() == tailCount;
        // 메시 투명이 없으면 입자끼리의 순서만 이 뷰의 시점으로 정한다.
        const bool bParticlesOnly = listBatch.empty() && particles._listBatch.empty() == false;
        if ( bTailUsable == false && bParticlesOnly == false )
            return;
        SW_PROFILE_SCOPE( "GT.GPUScene.build.viewTransparentOrder" );

        const uint32 defaultSortKey = engine::EngineScopeUtil::getSubsystem<Render2DSettings>().getDefaultSortKey();
        for ( const RenderViewRequest& view : listView )
        {
            if ( view._bRender == SW_FALSE )
                continue;
            const vector_reference<const GPUTransparentSortKey> listParticleKey = _particleSorter.sortBatches( particles, view._position, view._transparentSortAxis, defaultSortKey );
            if ( bParticlesOnly )
            {
                GPUViewTransparentOrder& order = _snapshot._listViewTransparentOrder.emplace_back();
                order._viewID                  = view._viewID;
                order._tailBase                = tailBase;
                GPUTransparentSorter::placeParticles( vector_reference<const GPUTransparentSortKey>{}, listParticleKey, order._listParticleSlot );
                _particleSorter.assignOrders( particles, order._listParticleSlot, view._position, view._transparentSortAxis );
                continue;
            }
            // 이 뷰의 시점으로 꼬리 키를 채운다. 후보 인덱스 칸에는 꼬리 번호를 넣는다(같은 깊이는 주 순서로 가른다).
            // 정렬과 순번 테이블은 `GPUTransparentSorter::updateViewOrder` 가 만든다.
            vector<GPUTransparentSortKey>& listViewSortKey = _transparentSorter.resizeViewKeys( tailCount );
            for ( uint32 tailIndex = 0; tailIndex < tailCount; ++tailIndex )
            {
                listViewSortKey[tailIndex] = makeTailSortKey( tailBase, tailIndex, *pListInstance, view._position, view._transparentSortAxis, defaultSortKey, tailIndex );
            }
            _snapshot._listViewTransparentOrder.push_back( _transparentSorter.updateViewOrder( view._viewID, tailBase, listBatch, listParticleKey ) );
            _particleSorter.assignOrders( particles, _snapshot._listViewTransparentOrder.back()._listParticleSlot, view._position, view._transparentSortAxis );
        }
    }

    bool GPUSceneBuilder::refreshInstancesInPlace( bool bPartialCollect )
    {
        // 이전 값은 마지막 발행본에서 읽기만 한다(`_meshBatchIndex` 와 `_materialIndex` 는 배치 구성이 같으므로
        // 그대로 옮긴다). 결과는 아무도 읽지 않는 링 슬롯에 쓴다. 되복사가 없다(GPUInstanceRing.h).
        const vector<GPUInstance>* pListPrevious = _instanceRing.getPublished();
        // 발행본은 칸 순이다 — 칸 수(후보 배열 길이)가 같아야 칸마다 이어 쓸 수 있다. 한 번이라도 전체 빌드를 하지 않았으면 쓸 수 없다.
        const bool bNoPreviousPublish = pListPrevious == nullptr || pListPrevious->empty() || pListPrevious->size() != _listScratchCandidate.size();
        if ( bNoPreviousPublish )
            return false;
        // 투명은 카메라 거리로 매 프레임 다시 정렬한다. 그 순서가 바뀌면 투명 인스턴스의 위치가 달라지지만
        // 불투명 접두부는 그대로다. 접두부만 제자리 갱신하고 꼬리는 새 순서로 다시 방출한다.
        const bool bTransparentOrderChanged = ( _listScratchTransparentIndex != _listBuiltTransparentIndex );
        // 불투명 · 투명의 경계는 스냅샷의 불투명 배치 수 하나다. 배치 수와 원소 항목 수는 그 경계로 자르므로 목록 길이를 넘을 수 없고
        // (`GPUSceneSnapshot::appendBatch`, `BatchElementTable::truncateToBatches`), 인스턴스 수만 발행본과 비교한다.
        const uint32 opaqueInstanceCount = _snapshot.getOpaqueInstanceCount();
        if ( bTransparentOrderChanged && opaqueInstanceCount > _instanceOrder.getCount() )
            return false;

        // 바뀐 슬롯만 기록해 둔다. 받는 쪽이 그 구간만 GPU 에 올린다. 구간이 너무 잘게 흩어지면 작은 업로드가 오히려 비싸므로
        // 상한을 넘기면 전체로 돌린다(그때는 구간 목록이 의미를 잃는다).
        _snapshot._listDirtyInstanceRange.clear();
        _snapshot._bAllInstancesDirty = SW_FALSE;
        bool bTooManyRuns             = false;

        // 바뀐 인스턴스만 훑는다. 부분 수집을 했으면 어느 후보가 달라졌는지 알고, 후보에서 인스턴스로 가는
        // 역매핑이 있으니 그 슬롯만 고치면 된다. 8000개 중 10개가 움직일 때 이 루프가 59µs 에서 1µs 로 준다.
        //
        // 회전 인스턴스 수는 모두 훑지 않으므로 증감으로 유지한다. 슬롯 하나를 고칠 때 옛 값이
        // 0이 아니었으면 빼고 새 값이 0이 아니면 더한다. 전체 훑기 경로만 0부터 다시 센다.
        // 투명 꼬리를 다시 만드는 프레임은 접두부를 통째로 훑는다. 더티 목록에는 위치가 바뀔 투명 후보도 섞여 있다.
        // 더티가 많으면 통째로 훑는다. 부분 훑기는 낡은 쓰기 슬롯을 먼저 발행본에 맞추는 복사(`syncWriteSlotFromPublished`)가 더 든다. 트랜스폼만 바뀐
        // 프리미티브는 몇 개든 부분 수집으로 오므로(큐브 8000개가 모두 움직여도) 여기서 가른다. 수집의 임계값과 같은 4분의 1이다.
        const bool bPartialRefresh = bPartialCollect && shouldRefreshAllInstances() == false && bTransparentOrderChanged == false;

        SW_PROFILE_SCOPE( "GT.GPUScene.build.refresh.loop" );
        // 쓰기 슬롯을 잡는다. 전체 훑기는 슬롯 전부를 새로 쓰므로 낡은 내용이 상관없고, 부분 훑기는 건드리지 않을 위치가
        // 발행본과 같아야 하므로 먼저 맞춘다(슬롯이 발행된 뒤 바뀐 구간만).
        vector<GPUInstance>& listPendingJob = allocateInstanceWriteSlot();
        // 칸 순이라 모든 칸을 돈다. 꼬리를 다시 만들 때는 투명 칸을 건너뛴다(꼬리 재방출이 쓴다).
        const size_t slotCount = pListPrevious->size();
        if ( bPartialRefresh )
        {
            {
                SW_PROFILE_SCOPE( "GT.GPUScene.build.refresh.sync" );
                syncWriteSlotFromPublished();
            }
            if ( refreshDirtyInstances( *pListPrevious, slotCount, bTooManyRuns ) == false )
                return false;
        }
        else
        {
            _snapshot._spinInstanceCount = 0;
            listPendingJob.resize( pListPrevious->size() );
            if ( refreshAllInstancesParallel( *pListPrevious, slotCount, bTransparentOrderChanged, _snapshot.getOpaqueBatchCount(), bTooManyRuns ) == false )
                return false;
            if ( bTransparentOrderChanged )
                appendTransparentTailRun( *pListPrevious, bTooManyRuns );
        }

        if ( bTooManyRuns )
        {
            _snapshot._listDirtyInstanceRange.clear();
            _snapshot._bAllInstancesDirty = SW_TRUE;
        }

        // 배치 구성은 그대로지만 회수 시계는 돌아야 한다. 안 그러면 물체가 움직이기만 하는 씬에서
        // 시계가 멈춰, 쓰이지 않게 된 머티리얼 원소가 영원히 회수되지 않는다(슬롯이 조금씩 샌다).
        // 지금 배치가 가리키는 원소는 모두 살아 있으므로 이번 빌드 번호로 스탬프를 찍어 둔다.
        // 부분 갱신 프레임에도 돌린다. 스탬프는 더티 인스턴스가 아니라 배치가 기록해 둔 (배치, 원소) 쌍 전부에 찍고, 부분 갱신은
        // 배치 구성이 그대로인 프레임이라(투명 꼬리도 다시 만들지 않는다) 그 목록이 지금 그리는 원소 그대로다. 주의: 부분 갱신
        // 프레임에 시계를 멈추면, 트랜스폼만 바뀐 프리미티브는 부분 수집으로 가므로(모두 움직이는 씬도 그렇다) 숨기거나 뺀 메시의
        // 원소를 다음 구조 변경까지 붙든다.
        // 스탬프는 원소에 찍는다. 인스턴스 8000개를 돌 필요 없이 배치가 기록해 둔 (배치, 원소) 쌍만 돈다.
        SW_PROFILE_SCOPE( "GT.GPUScene.build.refresh.stamp" );
        _materialRegistry.markBatchElements( _snapshot.getAllBatches(), _batchElementTable.getBatchRanges(), _batchElementTable.getElementIndices() );
        return true;
    }

    bool GPUSceneBuilder::refreshAllInstancesParallel( const vector<GPUInstance>& listPublishedInstance, size_t slotCount, bool bRebuildTail, uint32 publishedOpaqueBatchCount,
                                                       bool& inoutbTooManyRuns, const GPUBatchMemberFlag* pSkipFlag )
    {
        // 전체 훑기는 청크로 나눠 병렬로 돈다. 슬롯 구간이 연속이라 더티 구간도 청크 안에서 만들고
        // 끝난 뒤 경계만 이어 붙인다.
        //
        // 투명 꼬리도 같은 병렬 구간에서 다시 만든다. 블록 0이 꼬리다. 꼬리는 직렬(배치 방출)이고 청크 갱신과
        // 만지는 칸이 겹치지 않는다. 청크는 투명 칸을 건너뛰고(포인터로 쓴다), 꼬리는 투명 칸만 제자리에 쓴다(배열 크기는 그대로다).
        // 접두부 청크를 다 기다린 뒤에 꼬리를 시작하면 두 시간이 더해진다. 호출하는 스레드가 첫 블록을 집으므로
        // 꼬리는 대개 이 스레드가 돌고 워커들이 접두부를 나눠 갖는다. 워커가 먼저 집어도 결과는 같다.
        vector<GPUInstance>& listPendingJob = allocateInstanceWriteSlot();
        // 청크는 참여 스레드보다 넉넉히 많아야 한다(2048이면 불투명 6000개에 청크 셋이라 여섯 스레드 중 셋이 놀고,
        // 갱신 구간이 청크 하나의 길이가 된다).
        constexpr uint32 kRefreshChunkSize = 512;
        const uint32     chunkCount        = static_cast<uint32>( MathUtil::divideAndRoundUp<size_t>( slotCount, kRefreshChunkSize ) );
        _listRefreshChunk.resize( chunkCount );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            InstanceRefreshChunk& chunk = _listRefreshChunk[chunkIndex];
            chunk._start                = chunkIndex * kRefreshChunkSize;
            chunk._end                  = static_cast<uint32>( MathUtil::min<size_t>( chunk._start + kRefreshChunkSize, slotCount ) );
            chunk._spinCount            = 0;
            chunk._runCount             = 0;
            chunk._bFailed              = SW_FALSE;
            chunk._bTooManyRun          = SW_FALSE;
            chunk._bHighlightChanged    = SW_FALSE;
        }

        // 꼬리의 차례는 병렬 구간 안에서 붙으므로 붙일 공간을 먼저 확보한다. 꼬리는 투명 원소마다 차례 하나다.
        if ( bRebuildTail )
            _instanceOrder.reserve( static_cast<size_t>( _snapshot.getOpaqueInstanceCount() ) + _listScratchTransparentIndex.size() );

        struct RefreshJob
        {
            GPUSceneBuilder*   _pBuilder{ nullptr };
            GPUInstance*       _pInstance{ nullptr };
            const GPUInstance* _pPrevious{ nullptr };
            const GPUInstance* _pRaw{ nullptr };
            /// @brief 구성원 고치기의 드나든 칸 표시입니다. nullptr 이면 건너뛸 칸이 없습니다.
            const GPUBatchMemberFlag* _pSkipFlag{ nullptr };
            uint32                    _rawCount{ 0 };
            uint32                    _skipBatchFrom{ GPUSceneSlotBuffer::kHoleBatchIndex };
            InstanceRefreshChunk*     _pChunk{ nullptr };
            /// @brief 청크가 시작하는 블록 번호입니다. 1이면 블록 0이 투명 꼬리입니다.
            uint32 _firstChunkBlock{ 0 };

            void refreshRange( uint32 start, uint32 end ) const
            {
                for ( uint32 blockIndex = start; blockIndex < end; ++blockIndex )
                {
                    if ( blockIndex < _firstChunkBlock )
                    {
                        _pBuilder->rebuildTransparentTail();
                        continue;
                    }
                    refreshInstanceChunk( _pInstance, _pPrevious, _pRaw, _rawCount, _skipBatchFrom, _pSkipFlag, _pChunk[blockIndex - _firstChunkBlock] );
                }
            }
        };
        RefreshJob job{};
        job._pBuilder        = this;
        job._pInstance       = listPendingJob.data();
        job._pPrevious       = listPublishedInstance.data();
        job._pRaw            = _listScratchRaw.data();
        job._pSkipFlag       = pSkipFlag;
        job._rawCount        = static_cast<uint32>( _listScratchRaw.size() );
        job._skipBatchFrom   = bRebuildTail ? publishedOpaqueBatchCount : GPUSceneSlotBuffer::kHoleBatchIndex; // 투명 배치는 불투명 배치 뒤다
        job._pChunk          = _listRefreshChunk.data();
        job._firstChunkBlock = bRebuildTail ? 1u : 0u;

        // 블록 하나면 나눌 것이 없다. 그래서 임계값은 2다.
        EngineThreadAccess::parallelFor( chunkCount + job._firstChunkBlock, ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &RefreshJob::refreshRange, &job ) );

        // 합친다. 실패가 하나면 전체 실패이고, 구간은 경계가 맞닿으면 잇고 상한을 넘으면 전체 더티다.
        size_t totalRunCount = _snapshot._listDirtyInstanceRange.size(); // 구성원 고치기가 드나든 칸을 미리 실었을 수 있다
        for ( const InstanceRefreshChunk& chunk : _listRefreshChunk )
        {
            if ( chunk._bFailed != SW_FALSE )
                return false;
            _snapshot._spinInstanceCount += chunk._spinCount;
            if ( chunk._bHighlightChanged != SW_FALSE )
                _bBatchHighlightStale = SW_TRUE;
            if ( chunk._bTooManyRun != SW_FALSE )
                inoutbTooManyRuns = true;
            totalRunCount += chunk._runCount;
        }
        if ( inoutbTooManyRuns == false && totalRunCount > GPUInstanceDirtyRange::kMaxRunCount )
            inoutbTooManyRuns = true;
        if ( inoutbTooManyRuns )
            return true;
        for ( const InstanceRefreshChunk& chunk : _listRefreshChunk )
        {
            for ( uint32 runIndex = 0; runIndex < chunk._runCount; ++runIndex )
            {
                const GPUInstanceDirtyRange& run = chunk._arrRun[runIndex];
                if ( _snapshot._listDirtyInstanceRange.empty() == false &&
                     _snapshot._listDirtyInstanceRange.back()._start + _snapshot._listDirtyInstanceRange.back()._count == run._start )
                    _snapshot._listDirtyInstanceRange.back()._count += run._count;
                else
                    _snapshot._listDirtyInstanceRange.push_back( run );
            }
        }
        return true;
    }

    void GPUSceneBuilder::appendTransparentTailRun( const vector<GPUInstance>& listPublishedInstance, bool& inoutbTooManyRuns )
    {
        // 꼬리는 병렬 구간에서 이미 다시 방출했다 — 투명 칸을 제자리에 새로 썼다. 칸 순이라 투명 칸은 흩어져 있으므로, 발행본과 다른 칸만 구간으로 모은다
        // (정렬 순서만 바뀌고 배치 번호가 그대로인 칸은 올리지 않는다).
        const vector<GPUInstance>& listPendingJob = allocateInstanceWriteSlot();
        _listScratchDirtySlot.clear();
        for ( const uint32 slot : _listScratchTransparentIndex )
        {
            if ( slot >= listPendingJob.size() )
                continue;
            // 발행본보다 뒤에 붙은 칸은 견줄 값이 없다. 링의 다른 슬롯도 이 구간으로 따라잡으므로 바뀐 것으로 싣는다.
            const bool bUnchanged = slot < listPublishedInstance.size() && Memory::compare( &listPendingJob[slot], &listPublishedInstance[slot], sizeof( GPUInstance ) ) == 0;
            if ( bUnchanged )
                continue;
            _listScratchDirtySlot.push_back( slot );
        }
        appendDirtySlots( _listScratchDirtySlot, inoutbTooManyRuns );
    }

    bool GPUSceneBuilder::refreshDirtyInstances( const vector<GPUInstance>& listPublishedInstance, size_t slotCount, bool& inoutbTooManyRuns, const GPUBatchMemberFlag* pSkipFlag )
    {
        // 칸마다 인스턴스 하나를 옮기고 견주는 일이라 항목끼리 독립이다. 모두 움직이는 장면에서 구성원이 하나라도 드나들면 더티가 전부인 채로 여기 오므로 워커에 나눈다.
        // 읽기: 더티 목록 · 칸 표 · 건너뛸 표시 · 발행본 · raw. 쓰기: 제 결과 칸과 제 인스턴스 칸(더티 목록에 같은 칸이 두 번 없다). 공유 쓰기 없음.
        // 인스턴스 배열은 칸 순이라 후보 번호가 곧 원소 번호다.
        struct DirtyRefreshJob
        {
            const uint32*             _pDirtySlot{ nullptr };
            const uint32*             _pCandidateOfSlot{ nullptr };
            const GPUBatchMemberFlag* _pSkipFlag{ nullptr };
            const GPUInstance*        _pPrevious{ nullptr };
            const GPUInstance*        _pRaw{ nullptr };
            GPUInstance*              _pInstance{ nullptr };
            size_t                    _primitiveCount{ 0 };
            size_t                    _slotCount{ 0 }; ///< 발행본 · raw · 쓰기 슬롯이 모두 가진 칸 수

            void operator()( uint32 dirtyIndex, DirtyRefreshResult& outResult ) const
            {
                outResult                  = DirtyRefreshResult{};
                const uint32 primitiveSlot = _pDirtySlot[dirtyIndex];
                if ( primitiveSlot >= _primitiveCount )
                {
                    outResult._bFailed = SW_TRUE;
                    return;
                }
                const uint32 slot = _pCandidateOfSlot[primitiveSlot];
                if ( slot == kInvalidCandidateIndex )
                    return;
                // 구성원 고치기가 이미 쓴 칸(들어옴 · 빠짐)은 건너뛴다.
                if ( _pSkipFlag != nullptr && _pSkipFlag[slot] != GPUBatchMemberFlag::None )
                    return;
                // 표 밖이거나, 배치에 실렸다는 표와 발행본이 어긋났다 — 다시 나눈다.
                if ( slot >= _slotCount || _pPrevious[slot]._meshBatchIndex == GPUSceneSlotBuffer::kHoleBatchIndex )
                {
                    outResult._bFailed = SW_TRUE;
                    return;
                }

                // 배치 구성이 같으므로 _meshBatchIndex 와 _materialIndex 는 그대로다. 바뀐 것은
                // 트랜스폼과 바운드, 회전 시드, 스프라이트 프레임과 색뿐이다. 판정과 복사는 청크 갱신과 같은 헬퍼다.
                const GPUInstance& previous = _pPrevious[slot];
                GPUInstance&       instance = _pInstance[slot];
                instance                    = previous;
                GPUSceneBuilderInternal::copyPayload( _pRaw[slot], instance );
                outResult._bChanged          = Memory::compare( &instance, &previous, sizeof( GPUInstance ) ) != 0 ? SW_TRUE : SW_FALSE;
                outResult._bHighlightChanged = instance._highlight != previous._highlight ? SW_TRUE : SW_FALSE;
                outResult._bSpinAdded        = previous._spinSeed == 0 && instance._spinSeed != 0 ? SW_TRUE : SW_FALSE;
                outResult._bSpinRemoved      = previous._spinSeed != 0 && instance._spinSeed == 0 ? SW_TRUE : SW_FALSE;
            }
        };
        DirtyRefreshJob job{};
        job._pDirtySlot       = std::as_const( _listDirtyPrimitive ).data();
        job._pCandidateOfSlot = std::as_const( _listPrimitiveToCandidate ).data();
        job._pSkipFlag        = pSkipFlag;
        job._pPrevious        = listPublishedInstance.data();
        job._pRaw             = std::as_const( _listScratchRaw ).data();
        job._pInstance        = allocateInstanceWriteSlot().data();
        job._primitiveCount   = _listPrimitiveToCandidate.size();
        job._slotCount        = MathUtil::min( slotCount, MathUtil::min( _listScratchRaw.size(), listPublishedInstance.size() ) );
        _listRefreshResult.resize( _listDirtyPrimitive.size() );
        EngineThreadAccess::parallelFor( span<DirtyRefreshResult>( _listRefreshResult ), ParallelSchedule::byCost(), job );

        // 접기는 직렬이다. 더티 구간은 앞 칸에 이어지는지로 늘어나고 상한에서 멈추므로 목록 순서가 곧 결과다. 결과 칸(5 바이트)만 읽는다.
        // 더티는 만 단위라 칸마다 `vector` 를 거치지 않는다. 바뀐 칸을 모아 구간으로 한 번에 묶는다.
        const span<const DirtyRefreshResult> listResult = _listRefreshResult;
        VectorUtil::resizeForOverwrite( _listScratchDirtySlot, listResult.size() );
        uint32* const pChangedSlot = _listScratchDirtySlot.data();
        size_t        changedCount = 0;
        for ( size_t dirtyIndex = 0; dirtyIndex < listResult.size(); ++dirtyIndex )
        {
            const DirtyRefreshResult& result = listResult[dirtyIndex];
            if ( result._bFailed != SW_FALSE )
                return false;
            if ( result._bHighlightChanged != SW_FALSE )
                _bBatchHighlightStale = SW_TRUE;
            // 회전 인스턴스 수는 모두 훑지 않으므로 증감으로 유지한다.
            if ( result._bSpinRemoved != SW_FALSE && _snapshot._spinInstanceCount > 0 )
                --_snapshot._spinInstanceCount;
            else if ( result._bSpinAdded != SW_FALSE )
                ++_snapshot._spinInstanceCount;
            if ( result._bChanged != SW_FALSE )
                pChangedSlot[changedCount++] = job._pCandidateOfSlot[job._pDirtySlot[dirtyIndex]];
        }
        // 구간 목록은 구성원 고치기가 미리 채웠을 수 있다. 이어짐은 `GPUInstanceDirtyRange::appendSlots` 가 끝 구간으로만 본다.
        appendDirtySlots( span<const uint32>( pChangedSlot, changedCount ), inoutbTooManyRuns );
        return true;
    }

    void GPUSceneBuilder::refreshInstanceChunk( GPUInstance* pInstances, const GPUInstance* pPrevious, const GPUInstance* pRaw, uint32 rawCount, uint32 skipBatchFrom,
                                                const GPUBatchMemberFlag* pSkipFlag, InstanceRefreshChunk& chunk )
    {
        for ( uint32 slot = chunk._start; slot < chunk._end; ++slot )
        {
            // 구성원 고치기가 이미 쓴 칸(들어옴 · 빠짐)이다.
            if ( pSkipFlag != nullptr && pSkipFlag[slot] != GPUBatchMemberFlag::None )
                continue;
            // 칸 순이다. 구멍(실리지 않은 칸)은 그대로 두고, 꼬리를 다시 만드는 프레임의 투명 칸은 꼬리 재방출이 쓴다(배치 키가 같아 두 집합이 지난 발행과 같다).
            const GPUInstance& previous = pPrevious[slot];
            GPUInstance&       instance = pInstances[slot];
            if ( previous._meshBatchIndex == GPUSceneSlotBuffer::kHoleBatchIndex )
            {
                instance = previous;
                continue;
            }
            if ( previous._meshBatchIndex >= skipBatchFrom )
                continue;
            if ( slot >= rawCount )
            {
                chunk._bFailed = SW_TRUE;
                return;
            }

            // 배치 구성이 같으므로 _meshBatchIndex 와 _materialIndex 는 그대로다. 바뀐 것은
            // 트랜스폼과 바운드, 회전 시드, 스프라이트 프레임과 색뿐이다. 판정과 복사는 직렬 루프와 같은 헬퍼다.
            const GPUInstance& raw = pRaw[slot];
            instance               = previous;
            GPUSceneBuilderInternal::copyPayload( raw, instance );
            const bool bChanged = Memory::compare( &instance, &previous, sizeof( GPUInstance ) ) != 0;
            if ( instance._spinSeed != 0 )
                ++chunk._spinCount;
            if ( instance._highlight != previous._highlight )
                chunk._bHighlightChanged = SW_TRUE;

            if ( bChanged == false || chunk._bTooManyRun != SW_FALSE )
                continue;

            // 이어짐은 `GPUInstanceDirtyRange::appendSlot` 처럼 끝 구간의 끝으로만 본다(고정 배열이라 그 함수를 못 쓴다).
            const bool bContinuesRun = chunk._runCount > 0 && chunk._arrRun[chunk._runCount - 1]._start + chunk._arrRun[chunk._runCount - 1]._count == slot;
            if ( bContinuesRun )
                ++chunk._arrRun[chunk._runCount - 1]._count;
            else if ( chunk._runCount >= GPUInstanceDirtyRange::kMaxRunCount )
                chunk._bTooManyRun = SW_TRUE;
            else
                chunk._arrRun[chunk._runCount++] = GPUInstanceDirtyRange{ slot, 1 };
        }
    }

    optional<uint32> GPUSceneBuilder::findOpaqueInstanceSlot( uint32 primitiveIndex ) const
    {
        if ( primitiveIndex >= _listPrimitiveToCandidate.size() )
            return nullopt;
        const uint32 candidate = _listPrimitiveToCandidate[primitiveIndex];
        if ( isInOpaqueBatch( candidate ) == false )
            return nullopt;
        return candidate; // 칸 순 인스턴스 버퍼의 원소 번호(GPUScene 칸)다 — 차례가 아니다
    }

    bool GPUSceneBuilder::isInOpaqueBatch( uint32 candidateIndex ) const
    {
        // 구멍의 배치 번호(`kHoleBatchIndex`)와 투명 배치 번호는 불투명 배치 수 이상이다. 없는 후보 번호는 발행본 길이 밖이다.
        const vector<GPUInstance>* pListPublished = _instanceRing.getPublished();
        return pListPublished != nullptr && candidateIndex < pListPublished->size() && ( *pListPublished )[candidateIndex]._meshBatchIndex < _snapshot.getOpaqueBatchCount();
    }

    void GPUSceneBuilder::populateBatches()
    {
        // 전체 재구축이다. 받는 쪽은 모든 칸을 견주되 내용(배치 번호 포함)이 같은 칸은 올리지 않는다. 칸이 고정이라 칸에 묶인 GPU 상태(LOD 전환)는 그대로 이어진다.
        _snapshot._bAllInstancesDirty = SW_TRUE;
        _snapshot._listDirtyInstanceRange.clear();
        // 칸 순 배열이다 — 실리지 않은 칸은 구멍으로 남고, 배치 방출이 실린 칸을 제자리에 쓴다.
        allocateInstanceWriteSlot().assign( _listScratchCandidate.size(), GPUSceneSlotBuffer::makeHole() );
        _instanceOrder.clear();
        _instanceOrder.reserve( _listScratchCandidate.size() );
        _listCandidateMaterialElement.assign( _listScratchCandidate.size(), 0u );
        _bReuseMaterialElement       = SW_FALSE;
        _snapshot._spinInstanceCount = 0;
        _batchElementTable.clear();
        _opaqueBatchKey.clear();

        // 머티리얼 원소 인덱스는 프레임을 넘어 유지된다(언리얼 GPUScene 의 영속 PrimitiveID 에 해당한다).
        // 그룹을 통째로 지우고 인스턴스마다 다시 부여하면 O(N·M) 이고, 같은 머티리얼의 인덱스가 프레임마다 달라져
        // "바뀐 것만 올린다" 를 할 수 없다. 그래서 처음 본 (머티리얼, 인스턴스) 쌍에만 슬롯을 주고, 쓰이지 않으면
        // `GPUMaterialRegistry::freeUnusedMaterialElements` 가 지연 회수한다. 슬롯을 옮기지 않으므로 인덱스는 안정적이다.
        _materialRegistry.beginBuild();

        // 방출은 직렬이다. 원소 번호는 처음 본 차례가 정하고(위), 배치의 인스턴스 · 가시 구간과 원소 표는 앞 배치의 끝에서 이어지며, 차례 목록은 뒤에 붙인다.
        // 순서와 무관한 것은 인스턴스마다의 raw 복사뿐인데, 그 복사를 워커에 나누면 진다(`fillPayloadsAndPartition` 의 측정).
        if ( _listScratchOpaqueEntry.empty() == false )
        {
            uint32 batchStart{ 0 };
            for ( uint32 entryIndex = 1; entryIndex <= _listScratchOpaqueEntry.size(); ++entryIndex )
            {
                if ( entryIndex == _listScratchOpaqueEntry.size() || ( _listScratchOpaqueEntry[entryIndex]._key == _listScratchOpaqueEntry[batchStart]._key ) == false )
                {
                    emitBatch( _listScratchOpaqueIndex.data(), batchStart, entryIndex, BlendMode::Opaque );
                    // 구성원 고치기가 키로 배치를 찾는다. LOD 단계 배치(머리 뒤에 붙었다)는 메시가 널인 키라 어떤 후보와도 같지 않다.
                    _opaqueBatchKey.appendHead( _listScratchOpaqueEntry[batchStart]._key, _snapshot.getAllBatches().size() );
                    batchStart = entryIndex;
                }
            }
        }

        // 투명 꼬리를 자르는 위치는 기록하지 않는다. 스냅샷의 불투명 배치 수가 경계이고 인스턴스 · 원소의 위치는 거기서 끌어낸다.
        emitTransparentBatches();
        _listBuiltTransparentIndex = _listScratchTransparentIndex;
    }

    void GPUSceneBuilder::emitTransparentBatches()
    {
        // 먼 것부터 정렬된 투명 인덱스에서 키가 연속으로 같은 것만 합친다(메시, 퍼뮤테이션 해시, 컬 반전, 머티리얼이며 합치기가 꺼져 있으면 인스턴스까지).
        if ( _listScratchTransparentIndex.empty() == false )
        {
            uint32 batchStart{ 0 };

            // 배치 키의 머티리얼(`batchKeyMaterial`)은 대표 맵을 보지 않고 가른다. 아래 비교는 퍼뮤테이션 해시가 같을 때만
            // 머티리얼까지 온다. 합치기가 켜져 있으면 대표는 해시로만 정해지므로 두 쪽 다 머티리얼이 있으면 키가 같고(없는
            // 쪽의 키는 nullptr), 꺼져 있으면 키가 머티리얼 자신이다. 투명 원소마다 대표 맵을 찾으면 투명 2000
            // 개에 해시 조회 2000번이 직렬로 돈다. 이 판정은 맵의 내용과 무관하므로 맵에 넣을 것도 없다(맵은 불투명
            // 나누기가 비우고 다시 채운다).
            const DrawCandidate* pBatchHead = &_listScratchCandidate[_listScratchTransparentIndex[0]];

            for ( uint32 entryIndex = 1; entryIndex <= _listScratchTransparentIndex.size(); ++entryIndex )
            {
                const bool bEnd = entryIndex == _listScratchTransparentIndex.size();
                bool       bKeyChange{ false };
                if ( bEnd == false )
                {
                    const DrawCandidate& current            = _listScratchCandidate[_listScratchTransparentIndex[entryIndex]];
                    const bool           bKeyMaterialChange = ( _bMergeAcrossMaterials == SW_FALSE )
                                                                ? ( pBatchHead->_material != current._material )
                                                                : ( ( pBatchHead->_material == nullptr ) != ( current._material == nullptr ) );
                    const bool           bSectionChange     = pBatchHead->_sectionFirstIndex != current._sectionFirstIndex ||
                                                              pBatchHead->_sectionIndexCount != current._sectionIndexCount;
                    bKeyChange                              = ( pBatchHead->_mesh != current._mesh ) || bSectionChange || ( pBatchHead->_permutationHash != current._permutationHash ) ||
                                                              ( pBatchHead->_bReverseCulling != current._bReverseCulling ) || bKeyMaterialChange ||
                                                              ( _bMergeAcrossMaterials == SW_FALSE && pBatchHead->_instance != current._instance );
                }
                if ( bEnd || bKeyChange )
                {
                    emitBatch( _listScratchTransparentIndex.data(), batchStart, entryIndex, BlendMode::Transparent );
                    batchStart = entryIndex;
                    if ( bEnd == false )
                        pBatchHead = &_listScratchCandidate[_listScratchTransparentIndex[batchStart]];
                }
            }
        }
    }

    void GPUSceneBuilder::rebuildTransparentTail()
    {
        SW_PROFILE_SCOPE( "GT.GPUScene.build.refresh.transparentTail" );
        // 꼬리를 잘라 낸다. 용량은 남아 있으므로 다시 붙일 때 할당이 없다.
        // 경계는 스냅샷의 불투명 배치 수 하나다. 인스턴스 수와 원소 항목 수는 거기서 끌어낸다.
        // 인스턴스 배열은 칸 순이라 자르지 않는다. 투명 칸은 다시 방출하며 제자리에 새로 쓴다(배치 번호가 바뀐 칸만 바뀐 것으로 센다, `appendTransparentTailRun`).
        const uint32 opaqueInstanceCount = _snapshot.getOpaqueInstanceCount();
        _instanceOrder.truncate( opaqueInstanceCount );
        _batchElementTable.truncateToBatches( _snapshot.getOpaqueBatchCount() );
        _snapshot.truncateToOpaqueBatches();
        // 원소 인덱스는 지난 방출의 것을 그대로 쓴다(영속 ID). 새로 들어온 투명 칸의 것은 구성원 고치기가 먼저 정해 둔다.
        _bReuseMaterialElement = ( _listCandidateMaterialElement.size() == _listScratchCandidate.size() ) ? SW_TRUE : SW_FALSE;
        emitTransparentBatches();
        _bReuseMaterialElement     = SW_FALSE;
        _listBuiltTransparentIndex = _listScratchTransparentIndex;
    }

    GPUMeshBatch GPUSceneBuilder::makeBatchHead( const DrawCandidate& headCandidate, BlendMode blendMode )
    {
        GPUMeshBatch batch{};
        batch._mesh = headCandidate._mesh; // 소유권은 배치 머리 후보의 것이다.
        // 구간을 그리면 그 범위만이다 — 배치의 모든 후보가 같은 구간이다(배치 키).
        batch._sectionFirstIndex   = headCandidate._sectionIndexCount > 0 ? headCandidate._sectionFirstIndex : 0u;
        batch._indexCount          = headCandidate._sectionIndexCount > 0 ? headCandidate._sectionIndexCount : batch._mesh->getIndexCount();
        batch._blendMode           = blendMode;
        batch._bReverseCulling     = headCandidate._bReverseCulling;
        batch._bStaticShadowCaster = headCandidate._bStaticShadowCaster;
        // LOD 그룹은 불투명 배치뿐이다(`applyGPULODGroup`). 머리 배치가 단계 수를 들고, 낮은 단계 배치가 바로 뒤에 붙는다(`appendBatchGroup`).
        if ( headCandidate._lodContentID.isValid() && blendMode != BlendMode::Transparent )
            batch._lodLevelCount = batch._mesh->getLODCount();
        // 상수 버퍼(`_materialCb`)와 텍스처 슬롯은 렌더 스레드가 머리 원소(`_materialIndex`)의 프록시 · 사본으로 채운다(`GPUScene::upload`).
        batch._materialGroup = _materialRegistry.getOrCreateMaterialGroup( headCandidate._material.get(), _snapshot );
        // 퍼뮤테이션은 배치에 실제로 들어 있는 후보에서 뽑는다. 합치기가 켜지면 키의 인스턴스는 nullptr 이라,
        // 키로 물으면 대표 머티리얼의 define 만 나오고 인스턴스가 켠 키워드가 통째로 빠진다. 그 배치는
        // 잘못된 셰이더로 그려진다. 한 배치의 구성원은 모두 같은 퍼뮤테이션 해시를 가지므로 아무 구성원이나 맞다.
        batch._shaderPermutation = _materialRegistry.getOrCreateShaderPermutation( headCandidate._material.get(), headCandidate._instance.get(), headCandidate.usesFadeDither(), _snapshot );
        batch._materialIndex     = 0;
        return batch;
    }

    void GPUSceneBuilder::emitBatch( const uint32* pSourceIndex, uint32 begin, uint32 end, BlendMode blendMode )
    {
        const DrawCandidate& headCandidate = _listScratchCandidate[pSourceIndex[begin]];

        GPUMeshBatch         batch          = makeBatchHead( headCandidate, blendMode );
        vector<GPUInstance>& listPendingJob = allocateInstanceWriteSlot();
        batch._instanceBase                 = _instanceOrder.getCount(); // 차례 — 인스턴스 배열은 칸 순이다
        batch._instanceCount                = end - begin;
        // LOD 그룹이 없는 배치의 가시 구간은 인스턴스 구간과 같은 길이다(구간 시작만 앞 배치들의 가시 구간 끝에서 이어진다).
        batch._visibleBase     = _snapshot.getNextVisibleBase();
        batch._visibleCapacity = batch._instanceCount;

        // 인스턴스마다 자기 (머티리얼, 인스턴스) 원소를 받는다. 합치기가 켜져 있으면 한 배치에 여러 머티리얼이 들어간다.
        // 배치가 쓰는 원소는 중복 없이 기록해 둔다(회수 스탬프가 인스턴스가 아니라 이 목록을 돈다).
        const uint32 batchIndex = static_cast<uint32>( _snapshot.getAllBatches().size() );
        _batchElementTable.beginBatch();
        for ( uint32 entryIndex = begin; entryIndex < end; ++entryIndex )
        {
            const uint32         sourceIndex = pSourceIndex[entryIndex];
            const DrawCandidate& candidate   = _listScratchCandidate[sourceIndex];
            SW_ASSERT( sourceIndex < listPendingJob.size() );          // 칸 순 배열은 후보 수만큼이다(전체 방출은 구멍으로 채우고, 꼬리 재방출은 발행본 크기다)
            GPUInstance& gpuInstance    = listPendingJob[sourceIndex]; // 지역 사본을 거치지 않고 칸에 바로 쓴다
            gpuInstance                 = _listScratchRaw[sourceIndex];
            gpuInstance._meshBatchIndex = batchIndex;
            if ( _bReuseMaterialElement != SW_FALSE && sourceIndex < _listCandidateMaterialElement.size() )
                gpuInstance._materialIndex = _listCandidateMaterialElement[sourceIndex];
            else
                gpuInstance._materialIndex = _materialRegistry.assignMaterialElement( candidate._material, candidate._instance, batch._materialGroup, _snapshot );
            if ( sourceIndex < _listCandidateMaterialElement.size() )
                _listCandidateMaterialElement[sourceIndex] = gpuInstance._materialIndex;
            if ( entryIndex == begin )
                batch._materialIndex = gpuInstance._materialIndex;
            _instanceOrder.append( sourceIndex );
            // 원소를 못 받은 인스턴스는 구멍으로 싣는다. 원소 번호를 지어 넣으면 다른 머티리얼로 그려진다(오류는 레지스트리가 남겼다).
            if ( gpuInstance._materialIndex == kInvalidMaterialElement )
            {
                gpuInstance = GPUSceneSlotBuffer::makeHole();
                continue;
            }
            _batchElementTable.appendElement( gpuInstance._materialIndex );
            if ( gpuInstance._spinSeed != 0 )
                ++_snapshot._spinInstanceCount;
        }

        // 배치 목록은 한 벌이다. 불투명 · 투명은 스냅샷이 내주는 구간 뷰다.
        appendBatchGroup( std::move( batch ) );
    }

    void GPUSceneBuilder::appendBatchGroup( GPUMeshBatch&& head )
    {
        if ( head._lodLevelCount == 0u )
        {
            _snapshot.appendBatch( std::move( head ) );
            return;
        }
        const GPUMeshBatch     levelSource = head; // 붙이면 `head` 는 옮겨져 빈다
        const vector<MeshLOD>& listLOD     = levelSource._mesh->getLODs();
        _snapshot.appendBatch( std::move( head ) );
        for ( const MeshLOD& lod : listLOD )
        {
            GPUMeshBatch level       = levelSource;
            level._instanceBase      = levelSource._instanceBase + levelSource._instanceCount; // 인스턴스는 머리 배치가 가졌다 — 구간은 비고 시작만 이어 간다
            level._instanceCount     = 0;
            level._visibleBase       = _snapshot.getNextVisibleBase();
            level._visibleCapacity   = levelSource._visibleCapacity;
            level._lodLevelCount     = 0;
            level._lodError          = lod._error;
            level._sectionFirstIndex = lod._firstIndex;
            level._indexCount        = lod._indexCount;
            _batchElementTable.beginBatch(); // 원소는 머리 배치에 있다. 배치 번호와 나란한 빈 구간이다
            _snapshot.appendBatch( std::move( level ) );
        }
    }
} // namespace sw
