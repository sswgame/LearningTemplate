/**
 * @file GPUSceneSnapshot.h
 * @brief 게임 스레드가 만들고 렌더 스레드가 받는 씬 스냅샷입니다. 두 스레드가 공유하는 유일한 타입입니다.
 * @details 만드는 쪽은 `GPUSceneBuilder`(GT)이고, 받아서 GPU 에 올리는 쪽은 `GPUScene`(RT)이다. 두 클래스는 서로를 모르고
 *          이 구조체만 안다. 그래서 "GT 가 RT 의 값을 덮어쓴다", "RT 가 씬을 읽는다" 같은 실수는 컴파일되지 않는다.
 *          소유 규칙(shared_ptr 로 소유권을 함께 싣는다)은 `GPUSceneSnapshot` 주석을 참고한다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/RandomMix.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Scene/AnimationSkinAllocation.h"
#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Interface/InstanceCustomData.h"
#include "Engine/Rendering/Renderer/Scene/GPUSpriteInstanceData.h"
#include "Engine/Rendering/Renderer/VFX/VFXParticleOrder.h"
#include "Engine/Rendering/VFX/GPUParticle.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <climits>

namespace sw
{
    class Material;
    class MaterialInstance;
    class Mesh;
    struct MeshDynamicVertices; // Engine/Rendering/Graphics/Mesh/Mesh.h

    /// @brief 배치에 머티리얼 데이터 그룹이 없음을 나타냅니다(GPUMeshBatch::_materialGroup).
    inline constexpr uint32 kInvalidMaterialGroup = constant::InvalidIndex::kUint32;
    /// @brief 인스턴스가 받을 머티리얼 원소가 없음을 나타냅니다(`GPUMaterialRegistry::assignMaterialElement`). 그 인스턴스는 그리지 않습니다(구멍으로 싣는다).
    inline constexpr uint32 kInvalidMaterialElement = constant::InvalidIndex::kUint32;
    /// @brief 배치에 셰이더 퍼뮤테이션이 없음을 나타냅니다. 이 경우 패스가 자기 PSO 로 그립니다(GPUMeshBatch::_shaderPermutation).
    inline constexpr uint32 kInvalidShaderPermutation = constant::InvalidIndex::kUint32;

    /**
     * @brief GPU 인스턴스 하나를 나타냅니다. 월드 행렬, 바운드, 배치 인덱스, 머티리얼 원소 인덱스, 블렌드, 회전 시드, 스프라이트 프레임과 색을 가집니다.
     * @details 칸은 셰이더와 함께 컴파일하는 `Content/engine/resource/shaders/shared/instance/instance_data.hlsli` 의 `InstanceData` 하나에 선언하고 이 형식이 물려받는다(그래픽스와 컴퓨트가 함께 쓴다).
     *          여기에는 C++ 만 쓰는 플래그 값과 접근 함수만 둔다(칸을 더하지 못한다, 아래 static_assert). 칸의 C++ 쪽 출처는 다음과 같다.
     *          - `_sprite`: `GPUSpriteInstanceData::make`. 머티리얼 인스턴스가 아니라 여기에 싣는 이유는 `GPUSpriteInstanceData` 주석에 있다.
     *          - `_vertexAnimationPhase`: 군중 시스템이 VAT 로 넘길 때 그 캐릭터의 클립 시각에 맞춰 한 번 기록하고, 그 뒤로 바뀌지 않아 인스턴스를 다시 올리지 않는다.
     *          - `_highlight`: `GPUInstanceHighlight::pack`. `_appearance`: `MeshComponent::beginFadeIn`. `_skinSlot`: `MeshComponent::getSkinSlot`.
     *          - `_customData0` · `_customData1`: `InstanceCustomData`(`setCustomData`). 스프라이트 칸처럼 내용이고 배치 키가 아니다.
     *          - `_cameraFade`: `MeshComponent::setCameraFade`(`GPUSceneBuilder` 가 담는다). 블렌드 방식은 배치 키(`DrawCandidate::_blendMode`)라 인스턴스에 싣지 않는다.
     *          - `_motionKey`: `MeshComponent::getMotionHistoryKey`(`getMotionKey` · `setMotionKey`). 렌더 쪽(`GPUInstanceMotionHistory`)이 이 열쇠로 지난번 그린 월드 행렬을 찾는다
     *            (언리얼 프리미티브 프록시의 PreviousLocalToWorld 자리). 인스턴스 번호는 배치를 다시 나누면 바뀌므로 열쇠가 따로 있다.
     *          - `_slotSerial`: `PrimitiveRegistry::getPrimitiveSerials`. LOD 전환 상태(`gpu_cull.hlsl` 의 `g_LODState`)가 아래 8 비트를 적어 두고 다르면 전환을 처음부터 한다.
     *            칸 순 인스턴스 버퍼(`GPUSceneSlotBuffer`)는 같은 내용이어도 차례가 다르면 다시 올린다.
     *          - `_instanceFlags`: `Flag`. 패스 · 레이어 비트는 빌더가 올리고(`makeFlags`) 빈 칸 비트는 GPU 가 쓴다. 내용이라 배치 키에 들지 않는다.
     */
    struct GPUInstance : shadermath::InstanceData
    {
        /**
         * @brief 인스턴스 플래그의 비트입니다(`_instanceFlags`, 값은 binding_slots.hlsli 12 절 하나를 셰이더와 함께 읽는다).
         * @details 패스 비트는 "이 패스에서 보인다" 다. 컬링 행이 자기 패스 비트 하나를 들고, 인스턴스에 그 비트가 없으면 그 행에서 빠진다(언리얼 프리미티브 플래그 CastShadow ·
         *          bRenderInMainPass · bHiddenInSceneCapture 자리. 유니티 ShadowCastingMode.ShadowsOnly 는 메인 패스를 끄고 그림자만 켠 값이다).
         */
        ENUM( Flags )
        enum class Flag : uint32
        {
            Empty    = SW_INSTANCE_FLAG_EMPTY,     ///< GPU 메시 입자의 죽은 칸(GPU 만 쓴다)
            MainPass = SW_INSTANCE_FLAG_MAIN_PASS, ///< 장면을 그리는 뷰(주 시점 · 화면 사각형 · 에디터 뷰)와 비 가림 맵
            Shadow   = SW_INSTANCE_FLAG_SHADOW,    ///< 그림자 맵(뷰 그림자 · 캐스케이드 · 점광 · 스폿 타일)
            Capture  = SW_INSTANCE_FLAG_CAPTURE,   ///< 렌더 텍스처 뷰(CCTV · 백미러, 언리얼 SceneCapture)
        };
        /// @brief 레이어 마스크가 놓이는 비트 자리와 레이어 수입니다. 카메라 · 메시의 마스크는 아래 `kLayerCount` 비트만 뜻이 있다.
        static constexpr uint32 kLayerShift = SW_INSTANCE_LAYER_SHIFT;
        static constexpr uint32 kLayerCount = SW_INSTANCE_LAYER_COUNT;
        static constexpr uint32 kAllLayers  = SW_INSTANCE_LAYER_ALL_MASK; // 레이어가 단어의 남은 비트를 다 쓴다(아래 static_assert)
        /// @brief 메시의 기본 레이어(레이어 0)입니다. 유니티 renderingLayerMask 의 기본값과 같다.
        static constexpr uint32 kDefaultLayerMask = SW_INSTANCE_LAYER_DEFAULT_MASK;
        /// @brief 받는 쪽 조명 채널이 놓이는 비트 자리입니다. 채널 마스크는 빛과 같은 `shaderslot::kLightingChannelAllMask` · `kLightingChannelDefaultMask` 다.
        static constexpr uint32 kChannelShift = SW_INSTANCE_CHANNEL_SHIFT;
        static_assert( kAllLayers == ~0u >> kLayerShift, "SW_INSTANCE_LAYER_ALL_MASK must fill the word above the pass bits" );
        static constexpr uint32 kPassMask     = static_cast<uint32>( Flag::MainPass ) | static_cast<uint32>( Flag::Shadow ) | static_cast<uint32>( Flag::Capture );
        static constexpr uint32 kDefaultFlags = kPassMask | ( shaderslot::kLightingChannelDefaultMask << kChannelShift ) | ( kDefaultLayerMask << kLayerShift );
        static_assert( kDefaultFlags == SW_INSTANCE_FLAG_DEFAULT, "SW_INSTANCE_FLAG_DEFAULT (binding_slots.hlsli) must be every pass bit plus channel 0 and layer 0" );
        static_assert( ( ( kPassMask | static_cast<uint32>( Flag::Empty ) ) >> kChannelShift ) == 0u && ( ( shaderslot::kLightingChannelAllMask << kChannelShift ) >> kLayerShift ) == 0u &&
                           kLayerShift + kLayerCount == sizeof( uint32 ) * CHAR_BIT,
                       "instance pass bits sit below the lighting channel bits, which sit below the layer bits filling the rest of the word" );

        /**
         * @brief 패스 · 레이어 · 조명 채널 값에서 C++ 가 올리는 플래그를 만듭니다(빈 칸 비트는 GPU 가 쓴다). 레이어는 아래 `kLayerCount` 비트, 채널은 `shaderslot::kLightingChannelAllMask` 비트만 쓴다.
         * @details 카메라가 고르는 레이어와 빛이 고르는 채널은 다른 비트라 하나만 바꿔도 다른 쪽 판정이 움직이지 않는다.
         */
        static constexpr uint32 makeFlags( bool bMainPass, bool bShadow, bool bCapture, uint32 layerMask, uint32 lightingChannels )
        {
            return ( bMainPass ? static_cast<uint32>( Flag::MainPass ) : 0u ) | ( bShadow ? static_cast<uint32>( Flag::Shadow ) : 0u ) |
                   ( bCapture ? static_cast<uint32>( Flag::Capture ) : 0u ) | makeLightingChannelBits( lightingChannels ) | ( ( layerMask & kAllLayers ) << kLayerShift );
        }
        /** @brief 카메라 · 캡처 컬링 행의 레이어 비트입니다(`GPUCullView::_viewMask`, 인스턴스 플래그 자리로 민 카메라 마스크). */
        static constexpr uint32 makeViewLayerBits( uint32 viewLayerMask ) { return ( viewLayerMask & kAllLayers ) << kLayerShift; }
        /** @brief 조명 채널 비트를 인스턴스 플래그 자리로 민 값입니다. 그림자 컬링 행의 `_viewMask` 가 빛의 채널을 이 꼴로 든다. */
        static constexpr uint32 makeLightingChannelBits( uint32 lightingChannels ) { return ( lightingChannels & shaderslot::kLightingChannelAllMask ) << kChannelShift; }
        /**
         * @brief 플래그 @p instanceFlags 의 인스턴스가 패스 @p viewPass · 행 비트 @p viewBits(`makeViewLayerBits` 또는 `makeLightingChannelBits`)의 행에서 세어지는지입니다. gpu_cull.hlsl 의 빈 칸 · 패스 · 레이어 판정과 같은 식이다.
         * @details 컬링이 없는 길(`GPUScene::CPUFilteredSlots::collect`)이 이 함수로 슬롯 목록을 걸러 두 길이 같은 인스턴스를 그린다. 셰이더 식이 바뀌면 이 함수와 단위 테스트(TestGPUInstanceFlags)를 함께 고친다.
         */
        static constexpr bool isVisibleInView( uint32 instanceFlags, Flag viewPass, uint32 viewBits )
        {
            return ( instanceFlags & static_cast<uint32>( Flag::Empty ) ) == 0u && ( instanceFlags & static_cast<uint32>( viewPass ) ) != 0u && ( instanceFlags & viewBits ) != 0u;
        }

        /** @brief 움직임 기록의 열쇠입니다(셰이더 칸은 uint2, [0] 이 아래 32 비트). 0 이면 기록이 없다(인스턴스 배치 항목 · GPU 가 쓰는 칸). */
        uint64 getMotionKey() const { return static_cast<uint64>( _motionKey[0] ) | ( static_cast<uint64>( _motionKey[1] ) << 32 ); }
        /** @brief 움직임 기록의 열쇠를 적습니다(`getMotionKey` 의 역). */
        void setMotionKey( uint64 key )
        {
            _motionKey[0] = static_cast<uint32>( key );
            _motionKey[1] = static_cast<uint32>( key >> 32 );
        }
        /** @brief 사용자 값을 적습니다. 셰이더 칸은 `_customData0` · `_customData1` 이다. */
        void setCustomData( const InstanceCustomData& customData )
        {
            static_assert( InstanceCustomData::kCount == 2, "InstanceCustomData slots must match _customData0 and _customData1 of InstanceData" );
            _customData0 = customData._arrValue[0];
            _customData1 = customData._arrValue[1];
        }
    };
    static_assert( sizeof( GPUInstance ) == sizeof( shadermath::InstanceData ), "GPUInstance must not add fields to the shared InstanceData" );

    /// @brief GPU 인스턴스 LOD 그룹이 받는 메시의 최대 단계 수(LOD 0 포함)입니다. 더 많으면 그 메시는 CPU 가 단계를 고른다(`GPUSceneBuilder::applyGPULODGroup`).
    inline constexpr uint32 kGPULODMaxLevels = 8;

    static_assert( sizeof( InstanceCustomData ) == sizeof( float4 ) * InstanceCustomData::kCount, "InstanceCustomData must be exactly the float4 slots of InstanceData" );

    /**
     * @brief 같은 메시, 머티리얼, 퍼뮤테이션으로 그리는 인스턴스 배치입니다. 게임 스레드가 정한 값만 든다.
     * @details 렌더 스레드가 쓰는 GPU 값(정점 · 인덱스 버퍼 · 풀 시작 · 머티리얼 버퍼 · CB · 텍스처 슬롯)은 `GPUMeshBatchBinding` 으로 떼었다 — 그래서 배치 목록을
     *          불변 공유 값으로 실을 수 있다(`GPUSceneSnapshot::getAllBatches`).
     */
    struct GPUMeshBatch
    {
        shared_ptr<Mesh> _mesh;            ///< 소유권을 함께 싣는다. RT 가 upload() 에서 이 메시를 역참조한다.
        uint32           _indexCount{ 0 }; ///< 이 배치가 그리는 인덱스 수(구간 · LOD 단계, 아니면 LOD 0 전체)
        /// @brief 이 배치가 그리는 메시 구간 · LOD 단계의 첫 인덱스(메시의 그릴 인덱스 흐름 안 번호)입니다. 메시 전체면 0 입니다. RT 가 인덱스 풀 시작에 더한다(`GPUMeshBatchBinding::_firstIndex`).
        uint32 _sectionFirstIndex{ 0 };
        /**
         * @brief 인스턴스 배열 안에서 이 배치의 구간입니다. 배치의 인스턴스는 연속이고 구간은 앞 배치의 끝에서 빈틈없이 이어집니다.
         * @details 인스턴스 구간과 가시 구간(`_visibleBase`)은 다른 축이다. LOD 그룹의 낮은 단계 배치는 인스턴스를 가지지 않고(`_instanceCount` 0) 그룹의 인스턴스를
         *          공유하지만 컬링이 단계마다 가시 칸을 쓰므로 자기 가시 구간이 있다.
         */
        uint32 _instanceBase{ 0 };
        uint32 _instanceCount{ 0 };
        /**
         * @brief 가시 목록(컬링이 압축해 쓰는 인스턴스 번호 목록 `g_VisibleInstanceIDs`) 안에서 이 배치 구간의 시작입니다. 구간은 앞 배치의 끝에서 빈틈없이 이어집니다.
         * @details 간접 인자의 시작 인스턴스(`startInstanceLocation`)가 되고, 컬링이 `_visibleBase + 자리` 에 쓴다. LOD 그룹이 없으면 `_instanceBase` 와 같다.
         */
        uint32 _visibleBase{ 0 };
        /// @brief 가시 구간의 길이(이 배치에 보일 수 있는 인스턴스 수의 상한)입니다. LOD 그룹이 없으면 `_instanceCount` 와 같다.
        uint32 _visibleCapacity{ 0 };
        /**
         * @brief LOD 그룹의 머리 배치(단계 0)에만 있는 값으로 그룹의 단계 수입니다. 0 이면 그룹이 아닙니다(CPU 가 단계를 고르거나 단계가 하나뿐인 메시).
         * @details 그룹의 단계 배치는 머리 바로 뒤에 `_lodLevelCount - 1` 개 이어지고(같은 머티리얼 · 같은 메시, 정점 구간만 단계의 것) 인스턴스는 머리 배치 번호를
         *          `_meshBatchIndex` 로 가진다. 컬링(`gpu_cull.hlsl`)이 인스턴스마다 화면 오차로 단계를 골라 그 배치의 가시 구간에 쓴다.
         */
        uint32 _lodLevelCount{ 0 };
        /// @brief 그룹의 낮은 단계(1 이상) 배치에만 있는 값으로, 그 단계의 단순화 오차(메시 공간 단위)입니다(`MeshLOD::_error`).
        float32 _lodError{ 0.0f };
        /** @brief 배치 머리 인스턴스의 머티리얼 원소(`_materialGroup` 그룹의 `_listEntry` 인덱스)입니다. RT 가 이 원소의 (프록시, 사본)으로 `GPUMeshBatchBinding` 의 CB 와 텍스처 슬롯을 채운다. */
        uint32    _materialIndex{ 0 };
        BlendMode _blendMode = BlendMode::Opaque;
        /**
         * @brief 인스턴스의 월드 행렬식이 음수(거울 변환)인 배치입니다. 이 배치는 컬 모드를 뒤집은 PSO 로 그립니다(언리얼 `bReverseCulling`).
         * @details 거울 변환은 삼각형 감김 방향을 뒤집는다. 컬 모드를 그대로 두면 카메라 쪽 면이 잘리고 안쪽 면이 보인다. 컬 모드는 PSO 의 상태라
         *          배치 키에 들어간다. 한 배치의 인스턴스는 모두 같은 부호다(`FramePSOManager::resolveBatchPSO`).
         */
        uint8 _bReverseCulling{ SW_FALSE };
        /**
         * @brief 정적 메시(`MeshComponent::isStatic`)의 배치입니다. 배치 키라 불투명 배치는 정적과 움직이는 것이 섞이지 않는다(반투명은 그림자 패스가 그리지 않아 섞일 수 있다).
         * @details 그림자 캐시가 정적 배치만 캐시 층에, 움직이는 배치만 그 위에 그린다(`FrameGraphExecutor::drawLocalShadowTiles`).
         *          인스턴스 플래그(`GPUInstance::_instanceFlags`)로 옮기지 않는다. 두 층이 한 그림자 슬롯의 가시 목록을 배치 단위로 나눠 그리므로, 플래그로 가르면 층마다 컬링 슬롯이 하나씩 더 든다.
         */
        uint8 _bStaticShadowCaster{ SW_FALSE };
        /**
         * @brief 이 배치의 인스턴스에 있는 강조 방식 비트(`1 << InstanceHighlightStyle`, None 은 세지 않는다)입니다. 불투명 배치만 세고, LOD 단계 배치는 머리의 값을 받는다.
         * @details 강조 패스는 자기 방식의 비트가 있는 배치만 그린다(`FrameGraphExecutor::shouldDrawHighlightBatch`, 언리얼 CustomDepth 가 그 플래그의 프리미티브만 그리는 자리).
         *          배치 키가 아니고 인스턴스 내용의 요약이라, 강조나 구성원이 바뀐 빌드에서만 빌더가 다시 센다(`GPUSceneBuilder::computeBatchHighlightMasks`).
         */
        uint8 _highlightStyleMask{ 0 };
        /** @brief 머티리얼 데이터 그룹(셰이더 타입) 인덱스입니다(`GPUSceneSnapshot::getMaterialGroups`). 없으면 kInvalidMaterialGroup 입니다. */
        uint32 _materialGroup{ kInvalidMaterialGroup };
        /**
         * @brief 이 배치를 그릴 셰이더 퍼뮤테이션입니다. `_pListShaderPermutation` 의 인덱스이며 `GPUScene::findShaderPermutation` 으로 찾습니다.
         * @details 없으면 kInvalidShaderPermutation 이고, 그때는 패스가 자기 PSO 로 그린다. 배치 키에 이 퍼뮤테이션
         *          해시가 들어가므로, 한 배치의 인스턴스는 반드시 모두 같은 셰이더다.
         */
        uint32 _shaderPermutation{ kInvalidShaderPermutation };
        /**
         * @brief 이 배치가 그릴 인스턴스 칸을 가질 수 있으면 true 입니다(가시 구간이 비지 않았다).
         * @details CPU 인스턴스 수(`_instanceCount`)가 아니라 이것으로 거른다. LOD 그룹의 낮은 단계 배치는 인스턴스를 가지지 않지만(`_instanceCount` 0) 컬링이 채우는 구간이 있다.
         */
        bool hasDrawSlots() const { return _visibleCapacity != 0; }
    };

    /**
     * @struct GPUMaterialElementKey
     * @brief 머티리얼 데이터 원소 하나를 가리키는 키입니다. (머티리얼, 인스턴스) 쌍입니다.
     * @details 인스턴스가 없으면 머티리얼 자신이 원소다. 인스턴스는 CB 값만 덮어쓰므로 부모 머티리얼과 함께 봐야 한다.
     */
    // SW_OWNERSHIP_RAW_OK( _pMaterial, _pInstance ): 정체성 키다. 비교만 하고 역참조하지 않는다. 소유권을 실으면 키가 수명을 붙들어,
    //                                               회수되어야 할 머티리얼이 스냅샷이 사는 동안 살아남는다(그것이 원소 테이블이 따로 있는 이유다).
    struct GPUMaterialElementKey
    {
        static constexpr uint32 kPointerHashMultiplier = 1315423911u;

        Material*         _pMaterial{ nullptr };
        MaterialInstance* _pInstance{ nullptr };
        /** @brief 두 포인터가 모두 같으면 true 를 반환합니다. */
        bool operator==( const GPUMaterialElementKey& other ) const
        {
            return _pMaterial == other._pMaterial && _pInstance == other._pInstance;
        }
        /** @brief 포인터 둘을 섞은 해시입니다(`DefaultHash` 가 부른다). */
        size_t computeHash() const
        {
            size_t hash = reinterpret_cast<size_t>( _pMaterial ) * kPointerHashMultiplier;
            hash        = static_cast<size_t>( RandomMix::deriveSeed( hash, reinterpret_cast<uint64>( _pInstance ) ) );
            return hash;
        }
    };

    /**
     * @struct GPUShaderPermutation
     * @brief 머티리얼이 요구하는 셰이더 변형 하나입니다. 경로와 정적 define 으로 이루어집니다.
     * @details 언리얼의 `FMaterialShaderMap` 에 해당한다. 같은 .hlsl 이라도 정적 스위치가 다르면 다른 셰이더라서
     *          다른 PSO 로 그려야 한다. 주의: 셰이더 경로만 보면 유리 머티리얼처럼 always-define 을 가진 것이
     *          불투명 머티리얼과 한 배치로 합쳐지고, 배치는 PSO 하나로 그리므로 그 정보가 그냥 버려진다.
     *
     *          렌더 스레드는 씬을 볼 수 없으므로(Material* 을 따라갈 수 없다) 값으로 실어 보낸다.
     */
    struct GPUShaderPermutation
    {
        /// @brief 머티리얼이 선언한 셰이더입니다. 패스가 자기 셰이더를 쓰는 경우(그림자, 뎁스)에는 무시됩니다.
        string _shaderPath;
        /// @brief always-define, 정적 스위치, 멀티컴파일 선택을 합친 것입니다. 그대로 PSO 의 셰이더 define 이 됩니다.
        vector<string> _listDefine;
        /// @brief 머티리얼이 패스 위에 덮는 렌더 상태입니다(`Material::getRenderStateOverride`). 패스 → 머티리얼 순서로 합쳐 변형 PSO 를 만듭니다(`MaterialPSOVariantManager::createMaterialPSOVariant`).
        RenderStateOverride _renderStateOverride{};
        /**
         * @brief 기본 변형(런타임 스위치를 모두 끄고 등장 디더를 뺀 것, `Material::computeBaseShaderDefines`)의 퍼뮤테이션 번호입니다. 이 변형이 곧 기본이면 `kInvalidShaderPermutation` 입니다.
         * @details 변형 PSO 가 `Pending` 이고 직전 변형도 없으면 이 변형으로 대신 그린다(`FramePSOManager::resolveBatchPSO`). 기본 변형은 그보다 먼저 급한 줄에 들어간다.
         *          Godot 4.4 의 우버 셰이더 폴백(특수화 전에 일반 파이프라인으로 그림)과 같은 자리이고, 언리얼 PSO 프리캐시가 준비 안 된 PSO 를 건너뛰는 것보다 빈 화면이 없다.
         *          우버 셰이더(런타임 분기)를 따로 두지 않는다 — 쿠커가 이미 굽는 0 번 조합이 같은 일을 한다.
         *          같은 변형을 여러 머티리얼이 함께 쓰면 기본 변형을 아는 쪽(런타임 스위치를 켠 머티리얼)이 채운다(`GPUMaterialRegistry::getOrCreateShaderPermutation`). 처음 낸 쪽이 스위치 없는 머티리얼이어도 비지 않는다.
         */
        uint32 _basePermutation{ kInvalidShaderPermutation };
        /**
         * @brief PSO 키의 퍼뮤테이션 해시입니다. 셰이더 경로 · 덮는 렌더 상태 · 표지를 뺀 define 만 섞는다(PSO 서술이 읽는 것 전부).
         * @details 표지만 다른 변형은 값이 같아 PSO 객체 하나를 나눠 쓴다. 배치는 표지까지 섞은 레지스트리 키(`GPUMaterialRegistry::computePermutationHashFor`)로 갈린다 — 패스 거르기가 표지를 본다.
         */
        uint64 _psoHash{ 0 };
        /**
         * @brief 이 변형을 처음 낸 머티리얼이 스위치를 바꾸기 직전에 쓰던 변형의 `_psoHash` 입니다(없으면 0). 배치 키가 아니다.
         * @details 새 변형의 PSO 가 빌더에서 `Pending` 인 동안 드로우가 직전 변형의 `Ready` PSO 로 그린다(`FramePSOManager::resolveBatchPSO`) — 물체가 사라지지 않고 한두 프레임 늦게 바뀐다
         *          (언리얼 PSO 프리캐시의 "준비 안 된 PSO 는 기본 머티리얼로" 보다 덜 튄다). 같은 변형을 다른 머티리얼이 함께 쓰면 처음 낸 쪽의 직전 변형이다 — 경로가 같아
         *          셰이더는 같고 define 만 다르며, 그 몇 프레임의 차이만 남는다.
         */
        uint64 _fallbackPSOHash{ 0 };
    };

    /**
     * @struct GPUMaterialGroup
     * @brief (머티리얼 셰이더 경로, 원소 stride)별 머티리얼 데이터 원소 목록입니다. CPU 스냅샷의 일부입니다.
     * @details 원소 순서가 곧 materialIndex 다. 같은 셰이더에 같은 stride 인 머티리얼과 인스턴스만 한 버퍼에 쌓인다.
     */
    struct GPUMaterialGroup
    {
        /**
         * @struct Element
         * @brief 머티리얼 데이터 원소 하나입니다. (머티리얼, 인스턴스) 쌍의 정체성과 렌더 쪽 (프록시, 사본)입니다.
         * @details 키는 정체성이라 생포인터이고 역참조하지 않는다. 렌더 스레드가 읽는 것은 `_binding` 뿐이다 — Material 객체는 패킷에 실리지 않는다.
         *          게임 쪽 소유(사본을 새로 만들 대상)는 레지스트리가 가진다(`GPUMaterialRegistry::refreshMaterialBindings`). 인스턴스가 없으면 머티리얼 자신이 원소다.
         *          `_key._pMaterial` 이 nullptr 이면 회수된 빈 슬롯이다.
         */
        struct Element
        {
            GPUMaterialElementKey _key;
            MaterialRenderBinding _binding;
        };

        string          _shaderPath;
        uint64          _bufferKey{ 0 }; ///< 경로와 원소 stride 의 해시 — GPU 버퍼(`GPUScene::MaterialGroupBuffers`)의 열쇠
        vector<Element> _listEntry;
        // 원소 인덱스 테이블(키에서 인덱스, 마지막 사용 빌드, 프리리스트, 직전 조회)은 빌더의 것이다
        // (`GPUSceneBuilder::MaterialGroupState`). 스냅샷에는 RT 가 읽는 것만 싣는다. 테이블을 여기 두면
        // 프레임마다 패킷으로 복사된다(그룹마다 맵 하나와 벡터 둘).
    };

    /** @brief 인스턴스 배열에서 바뀐 구간 `[_start, _start + _count)` 입니다. */
    struct GPUInstanceDirtyRange
    {
        /**
         * @brief 빌더의 바뀐 구간 목록의 구간 수 상한입니다. 넘으면 "전체" 로 보내고 받는 쪽이 칸을 견줍니다.
         * @details 구간 목록 자체가 스냅샷에 실려 복사되기 때문이다. GPU 로 올릴 조각은 이 값과 무관하게 업로드가 바이트로 정한다
         *          (`RHIStructuredBuffer::uploadDirtyRegions`).
         */
        static constexpr uint32 kMaxRunCount = 256;

        uint32 _start{ 0 };
        uint32 _count{ 0 };

        /**
         * @brief 칸 @p slot 을 @p inoutListRun 의 끝 구간에 잇거나 새 구간으로 붙입니다.
         * @details 이어짐은 끝 구간의 끝으로만 판정한다. 따로 든 "직전 칸" 값으로 판정하면 미리 차 있던 목록과 어긋난다.
         * @return 새 구간이 필요한데 이미 @p maxRunCount 개면 false 이고 목록은 그대로입니다.
         */
        [[nodiscard]] static bool appendSlot( vector<GPUInstanceDirtyRange>& inoutListRun, uint32 slot, uint32 maxRunCount )
        {
            if ( inoutListRun.empty() == false && inoutListRun.back()._start + inoutListRun.back()._count == slot )
            {
                ++inoutListRun.back()._count;
                return true;
            }
            if ( inoutListRun.size() >= maxRunCount )
                return false;
            inoutListRun.push_back( GPUInstanceDirtyRange{ slot, 1u } );
            return true;
        }

        /**
         * @brief 칸 여럿을 목록 순서로 `appendSlot` 한 것과 같은 결과를 냅니다. 움직이는 물체는 만 단위라 칸마다 `vector` 를 거치지 않고 이어진 칸을 먼저 묶습니다.
         * @return 새 구간이 필요한데 이미 @p maxRunCount 개면 false 이고 목록은 그 앞까지만 붙어 있습니다.
         */
        [[nodiscard]] static bool appendSlots( vector<GPUInstanceDirtyRange>& inoutListRun, span<const uint32> listSlot, uint32 maxRunCount )
        {
            const uint32* const pSlot     = listSlot.data();
            const size_t        slotCount = listSlot.size();
            size_t              index     = 0;
            while ( index < slotCount )
            {
                const uint32 start    = pSlot[index];
                uint32       runCount = 1;
                while ( index + runCount < slotCount && pSlot[index + runCount] == start + runCount )
                {
                    ++runCount;
                }
                if ( appendSlot( inoutListRun, start, maxRunCount ) == false )
                    return false;
                inoutListRun.back()._count += runCount - 1u;
                index += runCount;
            }
            return true;
        }

        /** @brief 시작 순으로 넣는 구간 [@p start, @p start + @p count) 를 더합니다. 끝 구간에 겹치거나 이어지면 늘립니다. */
        static void appendMerged( vector<GPUInstanceDirtyRange>& inoutListRun, uint32 start, uint32 count )
        {
            if ( inoutListRun.empty() == false && start <= inoutListRun.back()._start + inoutListRun.back()._count )
            {
                GPUInstanceDirtyRange& back = inoutListRun.back();
                const uint32           end  = start + count;
                if ( end > back._start + back._count )
                    back._count = end - back._start;
                return;
            }
            inoutListRun.push_back( GPUInstanceDirtyRange{ start, count } );
        }
    };

    /**
     * @struct GPUSkinPalette
     * @brief 스킨드 메시 하나의 팔레트 구간입니다. 행은 `GPUSceneSnapshot::_pListSkinPaletteRow` 의 float4 이고, 본 하나가 세 행입니다(모델 공간 행벡터 4x4 의 0, 1, 2번 열).
     */
    struct GPUSkinPalette
    {
        shared_ptr<Mesh>           _mesh{};     ///< 스키닝할 메시(원본 — 칸마다 사본을 두지 않는다). RT 의 모프 풀이 원본 데이터 · 정점 수를 읽는다
        AnimationSkinAllocationKey _skinSlot{}; ///< 이 팔레트의 스킨 칸(번호는 인스턴스의 `GPUInstance::_skinSlot` 과 같다, 세대는 같은 번호의 새 주인을 가른다)
        /// @brief 변형할 LOD 단계(`MeshComponent::getLODIndex` — 그 칸이 그리는 단계 하나만 스키닝한다, 언리얼 스킨 캐시와 같다). 무효면 모든 단계(멤버마다 단계가 다른 군중 묶음)입니다.
        uint32 _lodIndex{ constant::InvalidIndex::kUint32 };
        uint32 _firstRow{ 0 };
        uint32 _boneCount{ 0 };
        uint32 _firstMorphWeight{ 0 }; ///< `GPUSceneSnapshot::_pListMorphWeight` 안에서 이 메시의 모프 가중치가 시작하는 위치
        uint32 _morphWeightCount{ 0 }; ///< 모프 가중치 수(0이면 모프 없음)
        /// @brief 듀얼 쿼터니언으로 스키닝한다(`SkinningMethod`). 팔레트 컴퓨트(skin_palette.hlsl)가 본을 나누고 mesh_skin.hlsl 이 그것으로 섞는다. 여기 행은 어느 방식이든 행렬이다.
        uint8 _bDualQuaternion{ SW_FALSE };
        /// @brief 이 칸의 결과는 없어도 된다(유닛이 어느 뷰의 절두체에도 없다 — `MeshComponent::isSkinResultOptional`). 변형 풀이 모자랄 때만 읽는다(`GPUDeformPool::update`).
        uint8 _bOptional{ SW_FALSE };
    };

    /**
     * @struct GPUTransparentParticleSlot
     * @brief 입자 그리기 하나가 투명 큐에서 그려지는 자리입니다. 메시 투명 배치와 방출기를 한 순서로 섞는 단위입니다(언리얼 · 유니티의 프리미티브 단위 정렬).
     * @details 목록은 그리는 순서로 놓이고 `_drawPosition` 이 줄지 않는다. 투명 패스는 그 뷰의 배치 순서에서 `_drawPosition` 번째 배치를 그리기 전에
     *          이 입자를 그린다(배치 수와 같으면 모든 배치 뒤). 배치와 방출기는 배치의 첫 인스턴스(그 뷰에서 가장 먼저 그리는 것)의 키와
     *          방출기 위치의 키로 비교한다(`GPUTransparentSorter::placeParticles`) — 배치 안을 가르지 않는다.
     */
    struct GPUTransparentParticleSlot
    {
        uint32 _particleBatchIndex{ 0 }; ///< `GPUSceneSnapshot::Particles::_listBatch` 의 번호
        uint32 _drawPosition{ 0 };       ///< 이 뷰의 투명 배치 순서에서 이 입자보다 먼저 그리는 배치 수
        /// @brief 이 뷰에서 방출기 안 입자를 그리는 순서(GPU 순서 버퍼의 구간). 정렬하지 않는 방출기(`VFXSortMode::None`)는 무효 구간이다
        VFXParticleOrder _order{};
    };

    /**
     * @struct GPUViewTransparentOrder
     * @brief 추가 뷰 하나의 투명 그리기 순서입니다. 주 뷰의 순서(꼬리 인스턴스 배치)는 그대로 두고, 이 뷰가 다르게 그릴 것만 싣습니다.
     * @details GT 가 그 뷰의 시점과 시선 축으로 꼬리를 다시 정렬해 만든다(`GPUSceneBuilder::computeViewTransparentOrders`). RT 는 순번 테이블을 정렬 디스패치(instance_sort.hlsl)에,
     *          배치 순서를 투명 패스 드로우 순서에 쓴다. 컬링이 없는 백엔드만 순번으로 배치 안을 다시 놓은 인스턴스 슬롯 스트림을 RT 에서 만든다
     *          (`GPUTransparentSorter::computeViewTailSlots`) — 배치 안 정렬은 GPU 정렬과 CPU 정렬 중 한 곳에서만 돈다.
     *          메시 투명 배치가 없고 입자만 있는 뷰는 순번이 nullptr 이고 배치 순서가 비며 입자 자리만 싣는다.
     */
    struct GPUViewTransparentOrder
    {
        shared_ptr<const vector<uint32>>   _pListRank;        ///< 꼬리 인스턴스(꼬리 시작 기준)마다 이 뷰에서 그리는 순번(0이면 가장 먼저, 곧 가장 멀다)
        vector<uint32>                     _listBatchOrder;   ///< 이 뷰에서 투명 배치를 그리는 순서(`GPUSceneSnapshot::getTransparentBatches` 의 번호)
        vector<GPUTransparentParticleSlot> _listParticleSlot; ///< 이 뷰에서 입자 그리기의 순서와 자리(`_drawPosition` 은 `_listBatchOrder` 안의 자리)
        uint64                             _viewID{ 0 };      ///< `RenderViewRequest::_viewID`
        uint32                             _tailBase{ 0 };    ///< 꼬리의 첫 인스턴스 번호(불투명 인스턴스 수)
    };

    /**
     * @struct GPUParticleBatch
     * @brief 방출기 하나의 입자 그리기입니다. 투명 정렬 후보 하나이며, 투명 패스가 메시 투명 배치 사이의 제자리(`GPUTransparentParticleSlot`)에 빌보드로 그립니다(`VFXParticleRenderer`).
     * @details 입자는 시뮬레이션 공간 좌표(`VFXSimulationSpace`)이고 `_world` 가 월드로 옮깁니다. GT 는 누적 단계 수의 요청만 싣고
     *          RT 가 컴퓨트로 입자를 만들어 간접 인자로 그린다(`VFXGPUSimulation`).
     *          텍스처는 경로로 싣고 RT 가 텍스처 캐시에서 빌립니다(캔버스 경로 이미지와 같다).
     */
    struct GPUParticleBatch
    {
        VFXGPUEmitterRequest _request{};                     ///< 시뮬레이션 요청
        float4x4             _world{};                       ///< 입자를 월드로 옮기는 행렬(행벡터 규약)
        float3               _sortPosition{};                ///< 투명 정렬의 깊이를 재는 방출기 자리(월드)
        hashed_string        _texturePath{};                 ///< 입자 텍스처(에셋 id)
        uint8                _bAdditive{ SW_FALSE };         ///< 더하기 블렌드(`VFXBlendMode::Additive`)면 SW_TRUE
        uint8                _bRibbon{ SW_FALSE };           ///< 띠(`VFXRenderMode::Ribbon`)면 SW_TRUE — 입자는 태어난 순서이고 이웃끼리 잇는다(입자 둘 이상)
        VFXSortMode          _sortMode{ VFXSortMode::None }; ///< 방출기 안 입자의 그리는 순서 — 렌더 스레드의 컴퓨트가 정렬한다(`VFXGPUParticleSortJob`)
        VFXSpriteDef         _sprite{};                      ///< 빌보드 정렬 · 플립북 · 소프트 파티클 — 렌더러가 그리기 기록으로 올린다
        /// @brief 방출기의 패스 · 레이어 비트입니다(`GPUInstance::_instanceFlags` 와 같은 꼴, `GPUSceneBuilder::makeInstanceFlags`). 입자 패스가 뷰 컬링 슬롯의 판정(`GPUCullSlotVisibility::isVisible`)으로 거른다.
        uint32 _instanceFlags{ GPUInstance::kDefaultFlags };
    };

    /**
     * @struct GPUVFXMeshEmitter
     * @brief GPU 로 시뮬레이션하는 메시 방출기 하나입니다. 입자 그리기가 아니라 메시 인스턴스 배치(`ProcessorType::GPU`)의 인스턴스 칸에 쓴다.
     * @details GT 는 배치 항목마다 그 프레임의 인스턴스 칸(칸 순 `getInstances()` 의 번호, 불투명 배치에 실린 것만)을 찾아 싣는다.
     *          RT 는 시뮬레이션 뒤 · 인스턴스 애니메이션과 컬링 앞에 그 칸들의 행렬 · 바운드 · 색을 쓰고(vfx_mesh_instance.hlsl), 컬링이 간접 인자를 만든다.
     */
    struct GPUVFXMeshEmitter
    {
        VFXGPUEmitterRequest             _request;            ///< 시뮬레이션 요청
        shared_ptr<const vector<uint32>> _pListInstanceSlot;  ///< 풀 자리마다 인스턴스 칸(`constant::InvalidIndex::kUint32` 면 이번 프레임에 실리지 않았다)
        float4x4                         _world{};            ///< 입자를 월드로 옮기는 행렬(행벡터 규약)
        float32                          _meshRadius{ 0.0f }; ///< 메시 원점에서 가장 먼 바운드 모서리(크기 1)
        float32                          _sizeScale{ 1.0f };  ///< 그 행렬의 최대 축 배율
    };

    /** @brief 배치에 실린 동적 메시 하나와 이 프레임의 정점 벌입니다(`Mesh::setDynamicVertices`). 렌더 스레드는 지금 정점을 이 벌에서 읽습니다(메시의 `getVertices` 는 처음 정점이다). */
    struct GPUDynamicMesh
    {
        const Mesh*                           _pMesh{ nullptr }; ///< 배치가 소유권을 든다(`GPUMeshBatch::_mesh`)
        shared_ptr<const MeshDynamicVertices> _pVertices;
    };

    /**
     * @struct GPUSceneSnapshot
     * @brief 게임 스레드가 만들어 렌더 패킷에 실어 렌더 스레드로 옮기는 모든 데이터입니다.
     *
     * @details 소유 규칙이 이 타입에 적혀 있다.
     *          - 머티리얼 · 인스턴스는 싣지 않는다. 렌더 쪽 객체와 불변 사본(`MaterialRenderBinding`)만 싣는다(게임 스레드 객체를 렌더 스레드가 읽지 않는다).
     *          - 렌더 스레드가 역참조하는 CPU 객체(메시, 머티리얼 프록시 · 사본)는 shared_ptr 로 소유권을 함께 싣는다.
     *            패킷이 살아 있는 동안(렌더 큐 깊이만큼) 게임 스레드가 놓아도 살아 있다. 생포인터는 정렬 키 같은
     *            정체성에만 쓰고 스레드를 넘어 역참조하지 않는다.
     *          - RT 가 upload() 에서 만드는 `GPUScene` 의 값(인스턴스와 간접 인자 버퍼, 간접 개수, 컬 뷰)은 여기 없다.
     *            그래서 옮겨질 수 없고, "한쪽만 만드는 값을 스냅샷이 매 프레임 덮어쓴다" 는 버그가 타입으로 막힌다.
     *            배치의 GPU 값(정점 버퍼 · 머티리얼 CB 등)도 여기 없다 — `GPUScene` 이 배치 번호로 따로 든다(`GPUMeshBatchBinding`).
     *          - 모듈(게임 DLL)이 만든 객체를 엔진이 마지막까지 가질 수 있으므로, 싣는 객체는 Engine 의
     *            create() 팩토리로 만든다(제어 블록이 Engine.dll 에 있다).
     */
    struct GPUSceneSnapshot
    {
        /**
         * @brief 칸 순 인스턴스 배열입니다(원소 번호 = GPUScene 칸 = 레지스트리 칸 = 빌더의 후보 번호, 실리지 않은 칸은 배치 번호가 무효인 구멍).
         *        값이 아니라 공유합니다. RT 는 읽기만 하므로 프레임마다 복사할 이유가 없습니다.
         *
         * @details 값으로 두면 `exportCPUSnapshot` 이 매 프레임 통째로 복사한다. 아무것도 움직이지 않는 정적 씬에서도
         *          인스턴스당 55ns(씬 오브젝트 8000개면 441µs)가 들고, 그것이 정적 씬에서 게임 스레드의 유일한 실제 작업이 된다.
         *
         *          배치 목록도 공유한다(아래 비공개 `_pListBatch`, 불투명 · 투명은 그 구간 뷰). RT 가 쓰는 GPU 값은 `GPUScene` 이 배치 번호로 따로 든다
         *          (`GPUMeshBatchBinding`) — 예전에는 그 값을 배치에 덧써서 공유하지 못하고 패킷마다 통째로 베꼈다(배치마다 shared_ptr 원자 연산).
         *          머티리얼 그룹 · 원소 목록도 같은 규칙으로 공유한다(`getMaterialGroups` · `getMutableMaterialGroups`). 렌더 스레드는 그룹을 읽기만 한다 —
         *          덧쓰는 칸이 없어 배치처럼 뗄 것이 없다(원소의 상수 버퍼는 `MaterialRenderProxy` 가, 그룹 버퍼는 `GPUScene` 이 따로 든다).
         */
        shared_ptr<const vector<GPUInstance>> _pListInstance;
        /**
         * @brief 그리는 차례(배치 순 — 배치의 `_instanceBase` · `_instanceCount` 가 이 번호다) → GPUScene 칸입니다. 불변 목록을 공유합니다. 차례가 바뀐 빌드(배치 구성원이 드나듦 ·
         *        투명 꼬리 재방출)만 새 목록을 싣습니다.
         * @details 인스턴스 배열(`_pListInstance`)은 칸 순이다. 컬링(`gpu_cull.hlsl` t3)은 차례마다 이 칸을 읽고, 컬링이 없는 길은 이 목록을 가시 목록 자리(`g_SwVisibleInstanceIDs`)에
         *          걸어 정점 셰이더가 차례 → 칸을 읽는다 — 한 셰이더가 두 길을 같은 형식으로 읽는다. 널이면 차례가 곧 칸이다(발행 전).
         */
        shared_ptr<const vector<uint32>> _pListInstanceSlot;
        /**
         * @brief `_pListInstanceSlot` 앞에 발행한 목록과, 그것과 값이 다를 수 있는 차례 구간입니다(시작 순 · 겹침 없음, `GPUInstanceOrder::takeChanges`).
         * @details 렌더 스레드는 올려 둔 목록이 이 앞 목록과 같은 객체일 때만 구간만 올리고, 아니면(받지 못한 스냅샷 · 업로드 실패) 통째로 올린다.
         *          목록을 붙들고 있어 풀이 그 주소를 다시 쓰지 않으므로 포인터 비교로 충분하다.
         */
        shared_ptr<const vector<uint32>> _pListInstanceSlotBase;
        vector<GPUInstanceDirtyRange>    _listDirtyOrderRange;
        /**
         * @brief 퍼뮤테이션 목록입니다. 배치의 `_shaderPermutation` 이 가리킵니다. 불변 목록을 공유합니다.
         * @details 문자열 경로와 define 목록이 든 값이라 프레임마다 복사하면 그 문자열들이 모두 힙 할당이다(프레임당 약 30회).
         *          빌더는 새 퍼뮤테이션이 나타날 때만 목록을 새로 만들어 바꿔 끼운다(copy-on-write). RT 는 읽기만 한다.
         */
        shared_ptr<const vector<GPUShaderPermutation>> _pListShaderPermutation;
        /// @brief 스킨드 메시마다의 팔레트 구간입니다. 작아서 복사합니다.
        vector<GPUSkinPalette> _listSkinPalette;
        /**
         * @brief 이번 프레임의 모델 공간 본 행 전부입니다(본 하나가 float4 세 개). 공유합니다. RT 는 읽기만 하고, GT 는 프레임마다 새 배열을 만듭니다.
         * @details 모델 공간은 애니메이션 시스템이 틱에서 만들고 빌더가 여기로 옮긴다. RT 가 모프 풀의 스킨 구간 순서로 다시 올리고(`GPUDeformPool::uploadSkinPalettes`) 역 바인드는 컴퓨트가 곱한다.
         */
        shared_ptr<const vector<float4>> _pListSkinPaletteRow;
        /**
         * @brief 이번 프레임의 모프 타깃 가중치 전부입니다(스킨드 메시마다 `GPUSkinPalette::_firstMorphWeight` 부터). 공유합니다. 팔레트 행과 같은 규칙입니다.
         * @details 유닛(`SkeletalMeshComponent::getMorphWeights`)이 내고, RT 가 팔레트 버퍼 뒤에 실어 스키닝 컴퓨트가 레스트에 차이를 더한다.
         */
        shared_ptr<const vector<float32>> _pListMorphWeight;
        /// @brief GPU 회전을 요청한 인스턴스 수입니다. 0이면 애니메이션 디스패치를 건너뜁니다.
        uint32 _spinInstanceCount{ 0 };
        /**
         * @brief 정점 애니메이션(VAT) 시계(초)입니다. 게임 스레드의 군중 시계(`AnimationCrowd::getClock`)를 `_shaderTimeRolloverSeconds` 주기로 접은 값으로,
         *        인스턴스 시간 오프셋(같은 주기로 접은 시계 기준 — `AnimationCrowd::getShaderClock`)과 더하면 CPU 가 본 클립 시각과 같습니다. 패스마다 PassCB `g_SwVertexAnimationTime` 으로 전달됩니다.
         */
        float32 _vertexAnimationTime{ 0.0f };
        /** @brief 셰이더로 보내는 시간을 접는 주기(초, `EngineConfig::_shaderTimeRollover`)입니다. 렌더러 시계(`FrameRenderState::getAnimationTime`)도 이 값으로 접는다. */
        float64 _shaderTimeRolloverSeconds{ 0.0 };
        /**
         * @brief 정적 그림자 세대입니다. 정적 메시가 움직이거나 바뀌거나 더해지거나 빠질 때,
         *        그리고 그림자 모양을 정하는 텍스처가 도착할 때 오른다(`GPUSceneBuilder::StaticShadowTracker`).
         * @details 그림자 캐시(`ShadowCachePolicy`)가 이 값이 바뀌면 캐시 층을 다시 그린다 — 언리얼이 정적 프리미티브의 등록 · 이동으로 캐시한 그림자 맵을 버리는 것과 같은 자리다.
         */
        uint64 _staticShadowGeneration{ 0 };
        /**
         * @brief LOD 단계 전환의 크로스페이드 시간(초)입니다. 0 이면 전환 없이 바로 바꾼다(`GPUSceneBuilder::setGPUInstanceLODCrossfadeSeconds`).
         * @details 빌더가 정하고 스냅샷이 싣는다 — 같은 값이 후보의 디더 변형 여부(GT)와 컬링의 전환 진행량(RT)을 가른다. 어긋나면 디더 변형이 없는 배치가 상보 값을 받는다.
         */
        Duration _lodCrossfade{};
        /**
         * @brief 빌더가 내보낸 차례(`GPUSceneBuilder::exportCPUSnapshot` 마다 1 씩, 처음이 1)입니다. 0 이면 빌더가 내보내지 않은 빈 스냅샷입니다.
         * @details 내용 바뀜(`_bCPUDirty`) · 바뀐 칸(`_bAllInstancesDirty` · `_listDirtyInstanceRange`)은 지난 스냅샷 기준의 차분이다. 받는 쪽은 번호가 이어지지 않으면
         *          (그리지 않고 끝난 패킷의 스냅샷을 받지 못했다) 차분을 믿지 않고 전체로 맞춘다(`GPUScene::applyCPUSnapshot` — 글리프 아틀라스 묶음 번호와 같은 길).
         */
        uint64 _exportSerial{ 0 };
        /**
         * @brief 바뀐 칸 구간들입니다(`_bAllInstancesDirty` 가 0일 때만 의미가 있습니다). 칸 순 배열의 번호라 배치를 다시 나눠도 드나든 칸만 든다.
         * @details 하나만 움직여도 인스턴스 버퍼 전체를 다시 올리면 8000개 중 10개만 움직여도 800개를 움직일 때와
         *          같은 100µs 가 든다. 그래서 바뀐 구간만 올린다. 구간이 너무 잘게 흩어지면
         *          작은 업로드가 오히려 비싸므로, 빌더가 개수 상한을 넘기면 전체로 돌린다.
         */
        vector<GPUInstanceDirtyRange> _listDirtyInstanceRange;
        /// @brief 이번 프레임에 그리는 추가 뷰마다의 투명 순서입니다. 뷰가 투명을 보지 않거나 꼬리가 없으면 비어 있으며, 그 뷰는 주 순서로 그립니다.
        vector<GPUViewTransparentOrder> _listViewTransparentOrder;
        /**
         * @struct Particles
         * @brief 이번 프레임의 입자 그리기 한 벌입니다. 메시 배치와 달리 씬이 그대로인 프레임에도 매번 다시 모은다(입자는 단계마다 움직인다 — `GPUSceneBuilder::populateParticleBatches`). 작아서 복사합니다.
         * @details 목록끼리 번호 · 길이가 짝이라 비우기 · 정렬 · 뷰 구간 붙이기는 `GPUSceneBuilder::ParticleSorter` 만 한다.
         */
        struct Particles
        {
            /// @brief 방출기마다의 입자 그리기입니다. 주 시점에서 먼 것부터(투명 정렬 규칙 `GPUTransparentSorter::isDrawnBefore`) 놓입니다.
            vector<GPUParticleBatch> _listBatch;
            /// @brief 주 시점에서 입자 그리기의 자리입니다. `_listBatch` 와 길이 · 순서가 같고, `_drawPosition` 은 주 투명 배치 순서 안의 자리입니다.
            vector<GPUTransparentParticleSlot> _listSlot;
            /**
             * @brief 방출기 안 입자의 정렬 일입니다. 자리의 `_order` 구간은 GPU 순서 버퍼 안의 자리다(`VFXGPUSimulation` 이 정렬해 쓴다) — 주 시점 일이 앞, 추가 뷰 일이 뒤다.
             * @details 입자 데이터는 옮기지 않는다(뷰들이 입자 버퍼 하나를 함께 쓴다). `ViewDepth` 는 (방출기, 뷰)마다, 나이 순서는 방출기마다 구간 하나다.
             */
            vector<VFXGPUParticleSortJob> _listGPUSort;
            /// @brief GPU 순서 버퍼가 담아야 할 칸 수입니다(정렬 일 구간의 합).
            uint32 _gpuOrderCount{ 0 };
            /// @brief GPU 로 시뮬레이션하는 메시 방출기들입니다(인스턴스 칸은 배치 구성을 따른다).
            vector<GPUVFXMeshEmitter> _listMeshEmitter;
        };
        Particles _particles;

        /// @brief 마지막 populateFromScene 이 내용을 바꿨는지 나타냅니다. RT 는 0이면 인스턴스 재업로드를 생략합니다.
        uint8 _bCPUDirty{ SW_TRUE };
        /**
         * @brief 불투명 배치의 강조 방식 비트(`GPUMeshBatch::_highlightStyleMask`)를 모두 합친 값입니다. 빌더가 배치 비트를 다시 셀 때 함께 구한다.
         * @details 그 방식의 배치가 없으면 패스가 렌더 패스를 열지 않는다(`executeHighlightPass`(GeometryPassExecutor.cpp)). 있으면 그 비트의 배치만 그린다. 불투명 배치를 모두 그리고
         *          정점 셰이더가 버리게 두면 강조가 하나만 있어도 씬의 모든 정점(스키닝 포함)을 패스마다 다시 돈다(기사 200 명 부하에서 2.6 ms).
         */
        uint8 _highlightStyleMask{ 0 };
        /**
         * @brief 1이면 이 스냅샷의 메시(동적 메시 밖)는 게임 스레드가 넘기기 전에 만들었다(`GPUUploadQueue::shouldCreateMeshes`) — 렌더 스레드는 다시 만들지 않는다.
         * @details 메시 하나를 만드는 쪽은 하나다(언리얼 `BeginInitResource` 가 한 번만 들어가는 것과 같은 자리). 0이면(GL · 큐를 끈 구성 · 큐 없는 화면 밖 캡처) 렌더 스레드가 만든다.
         *          예전에는 두 쪽이 모두 `Mesh::initRHI` 를 불렀고, 게임 스레드 생성이 실패한 메시는 두 스레드가 함께 다시 시도할 수 있었다.
         */
        uint8 _bMeshesCreatedBeforeHandoff{ SW_FALSE };
        /**
         * @brief 1이면 인스턴스 배열 전체가 바뀌었고, 0이면 `_listDirtyInstanceRange` 의 칸만 바뀌었습니다.
         * @details 전체 재구축은 1이고, 물체만 움직인 프레임은 0이다. 버퍼를 새로 만든 프레임도 받는 쪽이
         *          전체로 취급해야 한다. 새 버퍼에는 아직 아무것도 없기 때문이다.
         */
        uint8 _bAllInstancesDirty{ SW_TRUE };

        /** @brief 배치에 실린 동적 메시의 이 프레임 정점입니다(처음 실린 차례 — `exportCPUSnapshot` 이 내보낼 때마다 채운다. 전체 상태). */
        const vector<GPUDynamicMesh>& getDynamicMeshes() const { return _listDynamicMesh; }
        /** @brief @p pMesh 의 이 프레임 벌 @p pVertices 를 싣습니다. 여러 배치가 한 메시를 쓰므로 이미 실은 메시는 건너뜁니다. */
        void addDynamicMesh( const Mesh* pMesh, const shared_ptr<const MeshDynamicVertices>& pVertices )
        {
            if ( _mapDynamicMeshIndex.try_emplace( pMesh, static_cast<uint32>( _listDynamicMesh.size() ) ).second )
                _listDynamicMesh.push_back( GPUDynamicMesh{ pMesh, pVertices } );
        }
        /** @brief @p pMesh 의 이 프레임 벌입니다. 동적 메시가 아니면 nullptr 입니다. 배치마다 부르므로 상수 시간입니다. */
        const GPUDynamicMesh* findDynamicMesh( const Mesh* pMesh ) const
        {
            const auto it = _mapDynamicMeshIndex.find( pMesh );
            return it != _mapDynamicMeshIndex.end() ? &_listDynamicMesh[it->second] : nullptr;
        }

        /** @brief 셰이더 타입별 머티리얼 원소 목록입니다(배치의 `_materialGroup` 이 가리킨다). 아직 없으면 빈 목록입니다. */
        const vector<GPUMaterialGroup>& getMaterialGroups() const
        {
            static const vector<GPUMaterialGroup> s_listEmpty{};
            return ( _pListMaterialGroup != nullptr ) ? *_pListMaterialGroup : s_listEmpty;
        }
        /**
         * @brief 머티리얼 그룹 목록의 공유 참조입니다(렌더 스레드가 지난번 올린 목록을 붙든다 — `GPUScene::MaterialGroupBuffers::upload`).
         * @details 목록은 공유 중이면 고칠 때 베끼므로(`getMutableMaterialGroups`) 같은 포인터면 같은 내용이다. 붙든 쪽이 있으면 게임 스레드는 제자리에 고치지 않는다.
         */
        shared_ptr<const vector<GPUMaterialGroup>> shareMaterialGroups() const { return _pListMaterialGroup; }
        /**
         * @brief 고칠 머티리얼 그룹 목록입니다(게임 스레드의 `GPUMaterialRegistry` 만 부른다). 공유 중이면 베낀 새 목록을 둔다(copy-on-write).
         * @details 고치는 프레임(새 원소 · 회수 · 사본이 바뀐 원소)에만 부르게 해야 공유가 산다 — 바뀌지 않은 프레임은 목록 포인터 하나만 패킷으로 간다.
         *          use_count 가 1 이면 다른 참조가 없다(새 참조는 게임 스레드의 내보내기와, 이미 참조를 쥔 렌더 스레드의 `shareMaterialGroups` 에서만 생긴다 — 둘 다 1 에서 시작하지 않는다).
         */
        vector<GPUMaterialGroup>& getMutableMaterialGroups()
        {
            if ( _pListMaterialGroup == nullptr )
                _pListMaterialGroup = make_shared<vector<GPUMaterialGroup>>();
            else if ( _pListMaterialGroup.use_count() > 1 )
                _pListMaterialGroup = make_shared<vector<GPUMaterialGroup>>( *_pListMaterialGroup );
            return *_pListMaterialGroup;
        }

        /**
         * @brief 텍스처가 깊이 · 그림자의 모양을 정하는 퍼뮤테이션(알파 컷오프 · 변위)이 있으면 true 입니다.
         * @details 텍스처가 도착하면 그 그림자의 모양이 바뀌지만 SRV 번호가 그대로라 프리미티브도 머티리얼도 더럽지 않다(`GPUSceneBuilder::StaticShadowTracker::updateTextures`).
         */
        bool hasTextureShapedDepth() const
        {
            return _pListShaderPermutation != nullptr &&
                   ContainerUtil::containsIf( *_pListShaderPermutation, []( const GPUShaderPermutation& permutation )
            { return ContainerUtil::containsIf( permutation._listDefine, []( const string& define )
              { return define == kMaterialAlphaCutoffDefine || define == kMaterialDisplacementDefine; } ); } );
        }
        /** @brief 칸 순 인스턴스 배열을 반환합니다(구멍 포함). 아직 발행 전이면 빈 배열입니다. */
        const vector<GPUInstance>& getInstances() const
        {
            static const vector<GPUInstance> s_listEmpty{};
            return ( _pListInstance != nullptr ) ? *_pListInstance : s_listEmpty;
        }
        /** @brief 그리는 차례의 수입니다(배치에 실린 인스턴스 수 — 컬링 스레드 수). 차례 목록이 없으면 칸 수입니다. */
        uint32 getInstanceOrderCount() const
        {
            return static_cast<uint32>( _pListInstanceSlot != nullptr ? _pListInstanceSlot->size() : getInstances().size() );
        }

        /** @brief 모든 배치(불투명 다음 투명)를 반환합니다. 간접 슬롯 순서와 같습니다. */
        const vector<GPUMeshBatch>& getAllBatches() const
        {
            static const vector<GPUMeshBatch> s_listEmpty{};
            return ( _pListBatch != nullptr ) ? *_pListBatch : s_listEmpty;
        }
        /**
         * @brief 모든 배치의 원소를 고쳐 쓰는 뷰입니다(게임 스레드 빌더의 제자리 메시 교체). 배치를 더하거나 빼지는 못합니다.
         * @details 공유 중인 목록(패킷 · 렌더 스레드가 쥐었다)이면 먼저 베낀다(copy-on-write) — 고치는 프레임에만 새 목록이 발행된다.
         */
        vector_reference<GPUMeshBatch> getMutableBatches() { return vector_reference<GPUMeshBatch>( detachBatches() ); }
        /** @brief 불투명 배치 구간 `[0, 불투명 수)` 입니다. 목록을 바꾸면 무효입니다. */
        vector_reference<const GPUMeshBatch> getOpaqueBatches() const { return vector_reference<const GPUMeshBatch>( getAllBatches() ).first( _opaqueBatchCount ); }
        /** @brief 투명 배치 구간 `[불투명 수, 끝)` 입니다. 번호는 이 구간 안의 번호입니다(`GPUViewTransparentOrder::_listBatchOrder`). */
        vector_reference<const GPUMeshBatch> getTransparentBatches() const { return vector_reference<const GPUMeshBatch>( getAllBatches() ).subspan( _opaqueBatchCount ); }
        /** @brief 불투명 배치 수입니다. 투명 배치의 전역 번호는 이 값부터 시작합니다. */
        uint32 getOpaqueBatchCount() const { return _opaqueBatchCount; }
        /**
         * @brief 불투명 인스턴스 수입니다. 투명 인스턴스(투명 꼬리)는 이 번호부터 시작합니다.
         * @details 따로 기록하지 않고 마지막 불투명 배치의 인스턴스 구간 끝에서 읽는다. 배치의 인스턴스 구간은 0 부터 빈틈없이 이어지므로
         *          (`appendBatch` 가 지킨다) 이 값이 곧 불투명 인스턴스 수다.
         */
        uint32 getOpaqueInstanceCount() const { return computeInstanceEnd( _opaqueBatchCount ); }

        /**
         * @brief 배치를 끝에 붙입니다. 불투명 배치는 투명 배치보다 먼저 붙여야 하고, 인스턴스 구간과 가시 구간은 각각 앞 배치의 끝에서 시작해야 합니다.
         * @details 투명 배치 뒤에 불투명 배치를 붙이면 구간 경계가 깨지므로 멈춘다(간접 슬롯 순서가 불투명 다음 투명이다).
         *          인스턴스 구간에 빈틈이 있으면 `getOpaqueInstanceCount` 가 틀리고, 가시 구간에 빈틈이 있으면 가시 목록 크기(`getVisibleSlotCount`)가 틀리므로 그것도 멈춘다.
         *          두 구간이 한 단언이 아닌 이유는 둘이 다른 축이기 때문이다(LOD 그룹의 낮은 단계 배치는 인스턴스 구간이 비고 가시 구간만 있다).
         */
        void appendBatch( GPUMeshBatch&& batch )
        {
            const uint32 batchCount = static_cast<uint32>( getAllBatches().size() );
            SW_ASSERT( batch._instanceBase == computeInstanceEnd( batchCount ) );
            SW_ASSERT( batch._visibleBase == computeVisibleEnd( batchCount ) );
            if ( batch._blendMode != BlendMode::Transparent )
            {
                SW_ASSERT( _opaqueBatchCount == batchCount );
                ++_opaqueBatchCount;
            }
            detachBatches().push_back( std::move( batch ) );
        }
        /**
         * @brief 가시 목록의 칸 수입니다(모든 배치의 가시 구간 합). 컬링의 가시 목록 버퍼와 인스턴스 슬롯 스트림이 이 길이다.
         * @details LOD 그룹이 없으면 인스턴스 수와 같고, 그룹이 있으면 낮은 단계 배치의 구간만큼 더 길다.
         */
        uint32 getVisibleSlotCount() const { return computeVisibleEnd( static_cast<uint32>( getAllBatches().size() ) ); }
        /** @brief 다음에 붙일 배치의 가시 구간 시작입니다(= 지금까지의 가시 칸 수). */
        uint32 getNextVisibleBase() const { return getVisibleSlotCount(); }
        /** @brief LOD 그룹(`GPUMeshBatch::_lodLevelCount`)이 하나라도 있으면 true 입니다. 불투명 배치만 훑는다. */
        bool hasLODGroups() const
        {
            return ContainerUtil::containsIf( getOpaqueBatches(), []( const GPUMeshBatch& batch )
            { return batch._lodLevelCount > 1; } );
        }
        /** @brief 배치를 모두 지웁니다. */
        void clearBatches()
        {
            // 공유 중이면 베끼지 않고 새 빈 목록을 둔다(지울 내용을 베낄 까닭이 없다). 혼자 쥐었으면 용량을 남긴다.
            if ( _pListBatch != nullptr && _pListBatch.use_count() == 1 )
                _pListBatch->clear();
            else
                _pListBatch = make_shared<vector<GPUMeshBatch>>();
            _opaqueBatchCount = 0;
        }
        /** @brief 투명 배치를 지우고 불투명 배치만 남깁니다(투명 꼬리를 다시 붙이기 전). 혼자 쥔 목록이면 용량은 남습니다. */
        void truncateToOpaqueBatches() { detachBatches().resize( _opaqueBatchCount ); }

    private:
        /**
         * @brief 고칠 배치 목록입니다. 아무도 같이 쥐지 않았으면 그대로, 쥐었으면(패킷 · 렌더 스레드) 베낀 새 목록을 둔다(copy-on-write).
         * @details use_count 가 1 이면 다른 참조가 없다 — 새 참조는 이 스냅샷을 베끼는 쪽(게임 스레드의 `exportCPUSnapshot`)에서만 생긴다.
         *          렌더 스레드가 마지막 참조를 놓는 중이면 2 로 보여 한 번 더 베낄 뿐이다(틀리지 않는다).
         */
        vector<GPUMeshBatch>& detachBatches()
        {
            if ( _pListBatch == nullptr )
                _pListBatch = make_shared<vector<GPUMeshBatch>>();
            else if ( _pListBatch.use_count() > 1 )
                _pListBatch = make_shared<vector<GPUMeshBatch>>( *_pListBatch );
            return *_pListBatch;
        }
        /** @brief 앞쪽 `batchCount` 개 배치가 차지한 가시 구간의 끝입니다(배치가 없으면 0). */
        uint32 computeVisibleEnd( uint32 batchCount ) const
        {
            if ( batchCount == 0 )
                return 0;
            const GPUMeshBatch& lastBatch = getAllBatches()[batchCount - 1];
            return lastBatch._visibleBase + lastBatch._visibleCapacity;
        }
        /** @brief 앞쪽 `batchCount` 개 배치가 차지한 인스턴스 구간의 끝입니다(배치가 없으면 0). */
        uint32 computeInstanceEnd( uint32 batchCount ) const
        {
            if ( batchCount == 0 )
                return 0;
            const GPUMeshBatch& lastBatch = getAllBatches()[batchCount - 1];
            return lastBatch._instanceBase + lastBatch._instanceCount;
        }

    private:
        uint32 _opaqueBatchCount{ 0 }; ///< 앞쪽 불투명 배치 수. 불투명 · 투명의 경계는 이 값 하나다(인스턴스 · 원소의 경계는 여기서 끌어낸다).
        /**
         * @brief 배치 목록 한 벌입니다(공유 값). 불투명 배치 `[0, _opaqueBatchCount)` 다음에 투명 배치가 오며, 간접 슬롯과 일치합니다.
         * @details 불투명 · 투명 목록을 따로 두지 않고 구간 뷰만 내준다. 고치는 길은 위 함수뿐이라(모두 `detachBatches` 를 거친다) 경계가 깨지지 않고,
         *          공유 중인 목록을 제자리에서 고치는 일이 없다. 바뀌지 않은 프레임의 내보내기(`GPUSceneBuilder::exportCPUSnapshot`)는 포인터 하나다.
         */
        shared_ptr<vector<GPUMeshBatch>> _pListBatch;
        /** @brief 셰이더 타입별 머티리얼 원소 목록입니다(공유 값, `getMaterialGroups` · `getMutableMaterialGroups`). */
        shared_ptr<vector<GPUMaterialGroup>> _pListMaterialGroup;
        /** @brief 동적 메시의 이 프레임 벌입니다(`getDynamicMeshes`). 넣는 길은 `addDynamicMesh` 하나라 아래 표와 어긋나지 않는다. */
        vector<GPUDynamicMesh> _listDynamicMesh;
        /** @brief 메시 → `_listDynamicMesh` 의 번호입니다. */
        unordered_map<const Mesh*, uint32> _mapDynamicMeshIndex;
    };
} // namespace sw
