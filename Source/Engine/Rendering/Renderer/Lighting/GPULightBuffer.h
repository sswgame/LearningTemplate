/**
 * @file GPULightBuffer.h
 * @brief 씬의 라이트를 GPU 구조 버퍼 하나로 모읍니다. 언리얼의 라이트 데이터 버퍼에 해당합니다.
 *
 * [왜 상수 버퍼가 아닌가]
 * 라이트 수는 씬마다 다릅니다. 상수 버퍼에 고정 배열로 넣으면 상한이 곧 비용이 되고(안 쓰는 슬롯도
 * 매 프레임 업로드됩니다), 상한을 넘기는 순간 조용히 잘립니다. 이 엔진은 인스턴스, 머티리얼, 가시 목록이
 * 이미 모두 구조 버퍼이고 셰이더는 인덱스로 읽습니다. 라이트도 같은 방식으로 둡니다.
 *
 * [왜 드로우마다 바인딩하지 않는가]
 * 규약이 "드로우 사이에 바인딩이 바뀌지 않는다"이기 때문입니다. 라이트 버퍼는 패스당 한 번
 * 바인딩되고 포워드와 디퍼드가 같은 버퍼를 읽습니다.
 *
 * [그림자]
 * 그림자 맵은 방향광 캐스케이드 아틀라스와 로컬 빛 아틀라스 둘입니다(`FrameShadowData.h`). 그림자를 받는 빛은 원소의 `_params.x` 가 알려 주고, 방향광은 PassCB 의
 * 캐스케이드 상수를, 점광과 스폿은 빛 뒤에 붙은 타일 원소(`_params.w` 가 첫 타일의 상대 번호)를 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/Frustum.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Lighting/IESProfile.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"
#include "Engine/Rendering/Renderer/Lighting/LightAssetTable.h"
#include "Engine/Rendering/Renderer/Lighting/LightGrid.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHIDevice;
    class IRHIPassCommandList;
    class RHIUploadPhase;
    class Scene;
    struct ComputePipeline;
    struct LightProbeGrid;
    struct ReflectionProbeAsset;
    struct SceneVoxelizeInput;
    struct SkyLightData;

    /** @brief 쿠키(빛 텍스처)를 쓰는 빛 하나입니다 — 라이트 목록의 원소 번호와 텍스처 경로입니다. 렌더러가 칸을 나눠 그 원소의 `_extra.w` 에 적습니다(`LightCookieAtlas`). */
    struct GPULightCookie
    {
        uint32        _lightIndex{ 0 };
        hashed_string _texturePath{};
    };

    /**
     * @brief 실시간으로 갱신할 라이트 프로브 볼륨 하나의 요청입니다(`GPULightBuffer::collectSceneLights` 가 만들고 렌더 스레드의 `RealtimeProbeUpdater` 가 읽는다).
     * @details 볼륨 원소(`_volumeElement`)가 격자 모양(시작점 · 간격 · 수)과 프로브 버퍼 안의 자리를 이미 담고 있어 여기에는 갱신에만 필요한 값을 둔다.
     *          복셀 장면은 불변 공유 값이다 — 컴포넌트의 캐시와 같은 것을 가리키고, 렌더 스레드는 포인터가 바뀐 프레임에만 바뀐 구간을 다시 칠한다.
     */
    struct RealtimeProbeRequest
    {
        GPULight                             _volumeElement{};           ///< 라이트 목록에 넣은 볼륨 원소의 사본 - 격자 모양(시작점 `_colorIntensity.xyz` · 간격 `_directionType.xyz` · 수 `_params.xyz`)과 프로브 버퍼 안의 첫 프로브 번호(`_params.w`)
        uint64                               _volumeID{ 0 };             ///< 컴포넌트 번호 — 프레임을 넘는 기록(history)의 열쇠
        uint32                               _probeCount{ 0 };           ///< 볼륨의 프로브 수
        uint32                               _rayCount{ 0 };             ///< 프로브 하나를 한 번 갱신할 때 쏘는 광선 수
        uint32                               _updatePeriod{ 1 };         ///< 모든 프로브가 한 번씩 갱신되는 프레임 수
        float32                              _blend{ 1.0f };             ///< 새 값이 기록에 섞이는 비율
        float32                              _bounceAlbedo{ 0.5f };      ///< 닿은 면의 반사율
        float32                              _emissiveIntensity{ 0.0f }; ///< 광선이 닿은 발광 칸(`SceneVoxelizeInput::_listEmissionPalette`)의 빛에 곱하는 배율 — 0 이면 발광을 보지 않는다(이전 그림)
        shared_ptr<const SceneVoxelizeInput> _pVoxelScene;               ///< 광선이 걷는 점유 복셀
    };

    /**
     * @brief 스카이 라이트의 FrameCB 몫입니다 — 거른 하늘 텍셀이 프로브 버퍼에서 차지한 자리(`g_SkyLight`)와 확산 SH9(`g_SkyLightAmbient0..6`). 모두 0 이면 스카이 라이트가 없다.
     * @details SH9 는 씬에 하나라 상수다(언리얼 `SkyIrradianceEnvironmentMap` · 유니티 `unity_SHAr` 와 같은 자리). 픽셀마다 구조 버퍼를 일곱 번 읽지 않는다.
     */
    struct SkyLightConstants
    {
        float4 _location{};                                       ///< (옥타헤드럴 한 변 텍셀 수, 거칠기 단계 수, 프로브 버퍼의 첫 원소 번호, 0)
        float4 _arrAmbient[shaderslot::kLightProbeFloat4Count]{}; ///< 조도 / π 원소(`SH9Color::makeGPUElement`)
    };

    /**
     * @struct ReflectionFilterJob
     * @brief 거칠기 거르기 일 하나입니다 — 하늘이나 실시간 반사 프로브 하나의 단계 1 부터를 컴퓨트(reflection_filter.hlsl)가 채운다. 원소 번호는 프로브 버퍼(t13) 안의 float4 번호다.
     */
    struct ReflectionFilterJob
    {
        uint32 _firstTexel{ 0 };       ///< 단계 0 의 첫 원소
        uint32 _resolution{ 0 };       ///< 옥타헤드럴 한 변
        uint32 _levelCount{ 0 };       ///< 거칠기 단계 수
        uint32 _sampleCount{ 0 };      ///< 텍셀마다의 표본 수
        uint32 _firstSourceTexel{ 0 }; ///< 원본 밉 0 의 첫 원소(밉이 이어 붙는다)
        uint32 _sourceResolution{ 0 }; ///< 원본 밉 0 의 한 변
        uint32 _sourceMipCount{ 0 };   ///< 원본 밉 수
        uint32 _padding{ 0 };

        bool operator==( const ReflectionFilterJob& other ) const
        {
            const bool bSameTarget = _firstTexel == other._firstTexel && _resolution == other._resolution && _levelCount == other._levelCount && _sampleCount == other._sampleCount;
            const bool bSameSource = _firstSourceTexel == other._firstSourceTexel && _sourceResolution == other._sourceResolution && _sourceMipCount == other._sourceMipCount;
            return bSameTarget && bSameSource;
        }
    };
    static_assert( sizeof( ReflectionFilterJob ) == sizeof( float4 ) * SW_REFLECTION_FILTER_JOB_FLOAT4_COUNT, "reflection_filter.hlsl 의 일 한 줄과 크기가 같아야 한다" );

    /** @brief 프로브 버퍼(t13)에 올릴 원소와, 올린 뒤 GPU 가 거를 일입니다(`LightProbeElementBuilder::getElements`). */
    struct LightProbeElements
    {
        vector<float4>              _listElement;
        vector<ReflectionFilterJob> _listFilterJob;
    };

    /**
     * @class LightProbeElementBuilder
     * @brief 프로브 버퍼(t13)에 올릴 원소(라이트 프로브 SH9 · 반사 프로브 텍셀 · 실시간 볼륨의 0 자리 · 스카이 라이트 텍셀)를 모읍니다. 게임 스레드의 수집기가 프레임을 넘어 들고 있습니다.
     * @details 원소는 불변 공유 값(`getElements`)으로 렌더 스레드에 간다. 원소의 내용은 (컴포넌트 번호, 데이터 번호)의 차례와 실시간 볼륨의 프로브 수로 정해지므로
     *          그 열쇠가 지난 프레임과 같으면 펼치지 않고 지난 묶음을 그대로 준다 — 렌더 스레드는 같은 묶음이면 다시 올리지 않는다(`GPULightBuffer::uploadProbeElements`).
     *          예전에는 바뀐 것이 없어도 프레임마다 펼치고(게임 스레드) · 베끼고(렌더 스레드) · 올렸다(상한이면 프로브 하나에 프레임당 8.4 MB).
     *          자리 번호(볼륨의 첫 프로브 · 반사 프로브의 첫 텍셀)는 펼치기 전에 정해진다 — 라이트 원소는 프레임마다 만들고 원소 묶음만 다시 쓴다.
     */
    REFLECT( DevReflect )
    class SW_API LightProbeElementBuilder
    {
    public:
        /** @brief 프로브 버퍼(t13) 안 실시간 볼륨 하나의 자리입니다(`LightProbeElementBuilder::appendRealtimeVolume`). */
        struct RealtimeSlot
        {
            uint32 _probeBase{ 0 };      ///< 첫 프로브 번호(프로브 단위 — 볼륨 원소의 `_params.w`)
            uint32 _visibilityBase{ 0 }; ///< 가시성 모먼트 묶음의 첫 원소(float4 단위 — 볼륨 원소의 `_extra.x`, binding_slots.hlsli 8 절)
        };

        REFLECT_BODY( DevReflect );
        /** @brief 이번 수집을 시작합니다(열쇠와 원본 목록을 비운다. 지난 묶음은 남는다). */
        void begin();
        /**
         * @brief 베이크 볼륨 하나의 SH9 원소 자리를 잡습니다.
         * @param componentID · revision 데이터를 가리는 열쇠(`LightProbeVolumeComponent::getProbeDataRevision`)
         * @return 그 볼륨의 첫 프로브 번호(프로브 단위)
         */
        [[nodiscard]] uint32 appendBakedVolume( uint64 componentID, uint32 revision, const LightProbeGrid& grid );
        /**
         * @brief 실시간 볼륨 하나의 자리(0 으로 채운 프로브 @p probeCount 개의 SH9 원소, 그 뒤에 가시성 모먼트 묶음)를 잡습니다. 값은 GPU 의 갱신 컴퓨트가 쓴다.
         * @details 모먼트 묶음은 프로브 단위 번호가 어긋나지 않게 `kLightProbeFloat4Count` 의 배수로 올린다(`computeRealtimeElementCount`).
         */
        [[nodiscard]] RealtimeSlot appendRealtimeVolume( uint32 probeCount );
        /** @brief 반사 프로브 하나의 텍셀 자리를 잡고 첫 텍셀 번호(float4 단위)를 돌려줍니다. GPU 가 거를 데이터면 텍셀 뒤에 원본 밉 사슬이 붙는다(스카이 라이트도 같다). */
        [[nodiscard]] uint32 appendReflectionProbe( uint64 componentID, uint32 revision, const ReflectionProbeAsset& data );
        /**
         * @brief 스카이 라이트의 자리를 잡습니다 — 거칠기 단계의 옥타헤드럴 텍셀(반사 프로브와 같은 차례)이 붙는다. 확산 SH9 는 버퍼가 아니라 `getSkyLight` 의 상수다.
         * @details 스카이 라이트는 라이트 목록의 원소가 아니다(씬에 하나, 위치가 없다) — 자리와 SH9 는 `getSkyLight` 가 엔진 상수 모양으로 준다. 열쇠는 `SkyLightData::_revision` 이다.
         */
        void appendSkyLight( const SkyLightData& data );
        /**
         * @brief 면광원 LTC 표(`LTCTable`)의 자리를 잡고 첫 원소 번호(float4 단위)를 돌려줍니다. 한 수집에서 두 번째부터는 같은 번호를 돌려준다.
         * @details 면광원이 있는 수집만 부른다 — 없으면 표가 버퍼에 들지 않는다. 자리는 `kLightProbeFloat4Count` 의 배수로 올려 뒤에 오는 볼륨의 프로브 번호가 어긋나지 않게 한다.
         */
        [[nodiscard]] uint32 appendLTCTable();
        /**
         * @brief IES 프로필 @p path 의 구운 표(`IESProfile::_listBakedValue`, float4 `IESProfile::kBakedFloat4Count` 개)의 자리를 잡고 첫 원소 번호를 돌려줍니다.
         *        아직 읽는 중이거나 못 읽은 프로필이면 `shaderslot::kLightNoProfile` 입니다. 한 수집에서 같은 판은 같은 번호다.
         * @details 처음 보는 경로는 워커가 읽는다(`LightAssetTable`). 도착한 판과 다시 읽힌 판은 열쇠가 바뀌어 묶음을 다시 만든다.
         */
        [[nodiscard]] int32 appendLightProfile( const hashed_string& path );
        /** @brief 이번 수집에서 아직 읽는 중이라 빠진 IES 프로필 수입니다. */
        [[nodiscard]] uint32 countLoadingProfiles() const { return _profileTable.countLoading(); }
        /** @brief 이번 수집을 끝냅니다. 열쇠가 지난번과 다를 때만 원소를 펼쳐 새 묶음을 만든다. 잡은 자리가 없으면 묶음은 nullptr 입니다. */
        void finish();
        /** @brief 마지막 `finish` 의 원소 묶음입니다(자리가 없었으면 nullptr). 같은 내용이면 같은 포인터다. */
        const shared_ptr<const LightProbeElements>& getElements() const { return _pListElement; }
        /**
         * @brief 이번 수집의 스카이 라이트 상수입니다(FrameCB, binding_slots.hlsli 8 절). 스카이 라이트가 없으면 모두 0 이다(단계 수 0 — 셰이더가 읽지 않는다).
         */
        const SkyLightConstants& getSkyLight() const { return _skyLight; }
        /** @brief 실시간 볼륨의 복셀 장면을 고칠 때 바뀐 메시 칸을 모으는 임시 목록입니다(`GPULightBuffer::collectSceneLights`). 수집기가 프레임을 넘어 쥐어 용량을 다시 쓴다. */
        vector<uint32>& getMutableMeshChangeScratch() { return _listMeshChangeScratch; }
        /** @brief 그 사이 값이 바뀐 머티리얼 · 인스턴스를 모으는 임시 목록입니다. 쓰는 곳과 수명은 `getMutableMeshChangeScratch` 와 같습니다. */
        vector<const void*>& getMutableChangedOwnerScratch() { return _listChangedOwnerScratch; }

    private:
        /** @brief 펼칠 원본 하나입니다 — 여섯 중 하나만 쓴다. 원본은 수집(게임 스레드) 안에서만 산다. */
        struct Source
        {
            const LightProbeGrid*       _pGrid{ nullptr };
            const ReflectionProbeAsset* _pReflection{ nullptr };
            const SkyLightData*         _pSkyLight{ nullptr };
            uint32                      _realtimeProbeCount{ 0 };
            uint8                       _bLTCTable{ 0 };      ///< 면광원 LTC 표(`appendLTCTable`)
            const IESProfile*           _pProfile{ nullptr }; ///< IES 표(`appendLightProfile` — 판은 `_listProfileSlotScratch` 가 쥔다)
        };
        /** @brief 수집이 붙인 IES 판 하나와 그 첫 원소입니다. */
        struct LightProfileSlot
        {
            shared_ptr<const IESProfile> _pProfile;
            uint32                       _base{ 0 };
        };
        /** @brief LTC 표 자리의 원소 수입니다(표 + 프로브 단위로 올린 덧칸). */
        [[nodiscard]] static uint32 computeLTCTableElementCount();
        /** @brief IES 표 자리의 원소 수입니다(표 + 프로브 단위로 올린 덧칸). */
        [[nodiscard]] static uint32 computeLightProfileElementCount();
        /** @brief 원본 하나를 열쇠 두 단어(@p keyA · @p keyB)와 함께 이번 수집에 붙이고 원소 @p elementCount 개 자리를 잡습니다. */
        void appendSource( uint64 keyA, uint64 keyB, const Source& source, uint32 elementCount );
        /** @brief 원본 목록을 펼쳐 새 묶음을 만듭니다. */
        void rebuildElements();
        /** @brief 실시간 볼륨 하나가 프로브 버퍼에서 차지하는 원소 수(float4)입니다 — SH9 원소와 모먼트 묶음(`kLightProbeFloat4Count` 의 배수로 올림)의 합. */
        [[nodiscard]] FUNCTION( TestCallable )
        static uint32 computeRealtimeElementCount( uint32 probeCount );

    private:
        vector<uint64>                       _listKeyScratch;                                         ///< 이번 수집의 열쇠(원본마다 두 단어)
        vector<uint32>                       _listMeshChangeScratch;                                  ///< `getMutableMeshChangeScratch`
        vector<const void*>                  _listChangedOwnerScratch;                                ///< `getMutableChangedOwnerScratch`
        vector<uint64>                       _listKey;                                                ///< `_pListElement` 를 만든 열쇠
        vector<Source>                       _listSourceScratch;                                      ///< 이번 수집의 원본(차례대로)
        uint32                               _elementCountScratch{ 0 };                               ///< 이번 수집에서 잡은 원소 수(float4)
        uint32                               _ltcTableBaseScratch{ constant::InvalidIndex::kUint32 }; ///< 이번 수집의 LTC 표 첫 원소(잡지 않았으면 무효)
        SkyLightConstants                    _skyLight{};                                             ///< 이번 수집의 스카이 라이트 상수(`getSkyLight`)
        shared_ptr<const LightProbeElements> _pListElement;                                           ///< 마지막으로 만든 묶음
        LightAssetTable<IESProfile>          _profileTable;                                           ///< 경로마다 요청한 IES 프로필(수집을 넘어 쥔다)
        vector<LightProfileSlot>             _listProfileSlotScratch;                                 ///< 이번 수집이 붙인 IES 판
        vector<LightProfileSlot>             _listProfileSlotBuilt;                                   ///< `_pListElement` 를 만든 판 — 열쇠가 가리키는 주소가 다른 객체에 다시 쓰이지 않게 쥔다
    };

    /**
     * @class GPULightBuffer
     * @brief 프레임 라이트 목록을 구조 버퍼에 업로드하고 SRV 를 보관합니다. 뷰마다의 라이트 그리드 버퍼(t12)도 함께 소유합니다. 렌더 스레드가 소유합니다.
     */
    REFLECT( DevReflect )
    class SW_API GPULightBuffer
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief GPU 구간(`getGPULightBase` 부터 `getGPULightCount` 개)의 상한입니다 — 프레임 라이트 상한의 4분의 1입니다.
         * @details 라이트 버퍼는 [CPU 라이트][GPU 구간][그림자 타일] 순서입니다. GPU 구간은 컴퓨트(vfx_simulate.hlsl)가 파티클 라이트를 쓰는 자리이고, CPU 라이트 바로 뒤라서
         *          셰이더가 보는 라이트 수(`g_SwLightCount`)에 든다 — 라이트 그리드 생산자(light_grid.hlsl)와 조명 커서가 구간을 따로 알 필요가 없다.
         *          CPU 라이트 수는 이 구간만큼 줄여 CPU + GPU 가 `shaderslot::kMaxFrameLight` 를 넘지 않게 한다.
         */
        static constexpr uint32 kMaxGPULight = shaderslot::kMaxFrameLight / 4;
        static_assert( 0 < kMaxGPULight && kMaxGPULight < shaderslot::kMaxFrameLight, "GPU 구간은 프레임 라이트 상한 안의 일부여야 한다" );
        GPULightBuffer()                                   = default;
        ~GPULightBuffer()                                  = default;
        GPULightBuffer( const GPULightBuffer& )            = delete;
        GPULightBuffer& operator=( const GPULightBuffer& ) = delete;

        /** @brief @p producer 가 컴퓨트로 그리드(와 GPU 구간의 라이트)를 만들면 true 입니다 — 컴퓨트 PSO 가 있어야 합니다. */
        [[nodiscard]] static bool isComputeProducer( LightGridProducer producer );

        /** @brief 단위 하나 — 머리 원소와 뒤에 붙은 꼬리(자유 모양 2D 빛의 변 · 3D 빛의 확장 원소)의 구간과 중요도. 중요도가 음수면 어느 뷰에도 닿지 않아 뺀다. */
        struct LightUnit
        {
            float32 _importance{ 0.0f };
            uint32  _first{ 0 };
            uint32  _count{ 0 };
        };
        /** @brief `cullLightsToLimit` 의 임시 목록입니다. 부르는 쪽이 들고 있어 호출마다 다시 잡지 않는다(내용은 호출마다 비운다). */
        struct LightCullScratch
        {
            vector<Frustum>   _listFrustum;
            vector<LightUnit> _listUnit;
            vector<uint32>    _listOrder;
            vector<uint8>     _listKept;
        };

        /**
         * @brief 이번 프레임의 라이트와 그림자 타일 원소를 업로드 목록에 담습니다. 업로드는 뷰가 정해진 뒤 `update` 가 합니다.
         * @details 상한 처리(`shaderslot::kMaxFrameLight` 에서 GPU 구간을 뺀 몫)는 GPU 구간 수를 아는 `update` 가 합니다.
         *          @p listShadowTileElement(점광과 스폿 그림자 타일)는 라이트 뒤에 붙고 `getCount` 에 들지 않습니다.
         *          @p pListProbeElement(라이트 프로브 SH9 · 반사 프로브 텍셀, `LightProbeElementBuilder`)는 따로 프로브 버퍼(t13)로 올라갑니다. 불변 공유 값이라 베끼지 않고,
         *          지난번에 올린 묶음과 같은 포인터면 다시 올리지 않는다(실시간 볼륨이 있어 컴퓨트가 버퍼를 쓰는 프레임은 예전처럼 올린다 — 0 자리를 다시 깐다).
         * @param listMaskVolumeElement 마스크 볼륨 원소(`MaskVolumeComponent::collectGPUElements`, binding_slots.hlsli 10 절 SW_MASK_*). 그림자 타일 뒤에 붙고 `getCount` 에 들지 않는다.
         * @param bProbeWritable 실시간 프로브 볼륨이 있어 컴퓨트(`probe_update.hlsl`)가 프로브 버퍼를 쓴다 — 프로브 버퍼가 UAV 가 있는 기본 힙 버퍼가 된다.
         */
        void populate( const vector<GPULight>& listLight, const vector<GPULight>& listShadowTileElement, const vector<GPULight>& listMaskVolumeElement,
                       const shared_ptr<const LightProbeElements>& pListProbeElement, bool bProbeWritable );

        /**
         * @brief 라이트 버퍼를 올리고, 뷰마다 라이트 그리드를 준비합니다.
         * @param listGridViewProj 그리드를 만들 뷰의 뷰-투영(셰이더의 `g_ViewProj` 와 같은 값). 순서가 그리드 번호입니다.
         * @param producer CPU 면 여기서 만들어 그리드 버퍼(t12)로 올리고, GPU 면 뷰 정보만 올리고 그리드 버퍼(UAV)를 잡습니다 — 채우기는 `dispatchLightGrid`(LightGridPassExecutor.cpp).
         *                 None 이면 그리드 없이 올립니다.
         * @param requestedGPULightSlotCount GPU 방출기들이 요청한 파티클 라이트 슬롯의 합. 생산자가 GPU 가 아니면 오류를 한 번 남기고 0 으로 받는다(`selectGPULightSlotCount`).
         * @details 프로브 버퍼(t13)는 라이트가 하나도 없어도 올린다 — 스카이 라이트는 라이트 원소 없이 그 버퍼만 쓴다(빛이 없는 하늘 장면).
         *          용량은 `ensureCapacity` 가 필요할 때만 다시 잡습니다. 그리드를 만들지 못한 뷰(투영이 깨졌다)와 GPU 그리드 버퍼를 만들지 못한 프레임은
         *          오류를 한 번 남기고 그리드 없이 그립니다(셰이더는 목록 전체를 돈다 — 그림은 같고 비용만 다르다).
         *          GPU 구간이 있으면 라이트 버퍼는 UAV 가 있는 기본 힙 버퍼이고, 구간은 죽은 라이트(점광, 반경 0 — 그리드에 들지 않는다)로 채워 올린다.
         *          컴퓨트가 쓰지 못한 슬롯(건너뛴 방출기)이 지난 프레임의 낡은 라이트로 남지 않게 한다.
         */
        void update( const RHIUploadPhase& phase, const vector<float4x4>& listGridViewProj, LightGridProducer producer, uint32 requestedGPULightSlotCount );

        /** @brief 라이트 버퍼입니다. 셰이더가 SRV 로 읽습니다. */
        const RHIStructuredBuffer& getBuffer() const { return _buffer; }
        /** @brief GPU 에 올라간 라이트 수(CPU 라이트 + GPU 구간)입니다. 셰이더 루프가 이 수만큼 돕니다. */
        uint32 getCount() const { return _count; }
        /**
         * @brief `populate` 에 준 라이트 목록의 번호 @p sourceIndex 가 올라간 버퍼에서 몇 번인지 돌려줍니다. 상한을 넘어 빠진 원소면 `constant::InvalidIndex::kUint32` 입니다.
         * @details 상한을 넘은 프레임은 원소를 골라 줄이므로(`cullLightsToLimit`) 번호가 당겨진다. 목록 번호를 셰이더에 넘기는 값(접촉 그림자 채널)은 이 번호로 옮긴다.
         *          `update` 전에는 번호를 그대로 돌려준다(줄이기는 `update` 가 한다).
         */
        [[nodiscard]] uint32 findUploadedLightIndex( uint32 sourceIndex ) const;
        /** @brief GPU 구간의 첫 라이트 번호입니다(= 올라간 CPU 라이트 수). 방출기의 슬롯 구간은 여기서부터 이어집니다. */
        uint32 getGPULightBase() const { return _cpuCount; }
        /** @brief 이번 프레임에 올린 CPU 라이트 `getGPULightBase` 개입니다(상한에 맞춰 고른 뒤의 목록 — 셰이더가 앞에서부터 읽는 것과 같다). */
        [[nodiscard]] vector_reference<const GPULight> getUploadedLights() const { return vector_reference<const GPULight>( _listUploadedLight.data(), _cpuCount ); }
        /** @brief 이번 프레임에 받은 GPU 구간의 슬롯 수입니다. 0 이면 GPU 라이트를 쓰지 않는 프레임(또는 생산자가 GPU 가 아니라 거절한 프레임)입니다. */
        uint32 getGPULightCount() const { return _gpuLightCount; }
        /** @brief GPU 구간을 쓰는 컴퓨트의 UAV 입니다. 구간이 없거나 UAV 를 만들지 못했으면 `kInvalidDescriptorIndex` 입니다. */
        RHIUnorderedAccessIndex getGPULightUAV() const { return _gpuLightCount > 0 ? _buffer._uav : kInvalidDescriptorIndex; }
        /** @brief `update` 에 준 뷰 @p gridIndex 의 그리드 첫 단어입니다(PassCB `g_SwLightGridBase`). 그리드가 없으면 `constant::InvalidIndex::kUint32` 입니다. */
        uint32 getGridBase( uint32 gridIndex ) const { return gridIndex < _listGridBase.size() ? _listGridBase[gridIndex] : constant::InvalidIndex::kUint32; }
        /** @brief 이번 프레임의 그리드 버퍼(t12)입니다. 생산자가 CPU 면 동적 버퍼, GPU 면 기본 힙 버퍼입니다. 그리드가 없으면 nullptr 입니다. */
        const RHIStructuredBuffer* findGridBuffer() const;
        /** @brief 마스크 볼륨의 첫 원소 번호입니다(PassCB `g_SwMaskVolumeFirst`). */
        uint32 getMaskVolumeFirst() const { return _maskVolumeFirst; }
        /** @brief 이번 프레임에 올린 마스크 볼륨 수입니다(PassCB `g_SwMaskVolumeCount`). */
        uint32 getMaskVolumeCount() const { return _maskVolumeCount; }
        /** @brief 셰이더에 걸 수 있는 상태인지 확인합니다. 빛이 없어도 마스크 볼륨이 있으면 건다. */
        bool isBindable() const { return ( _count > 0 || _maskVolumeCount > 0 ) && _buffer._buffer != nullptr && _buffer._srv != kInvalidDescriptorIndex; }
        /** @brief 라이트 프로브 SH9 · 반사 프로브 · 스카이 라이트 버퍼(t13)입니다. 이번 프레임에 올린 원소가 없으면 nullptr 입니다(볼륨 원소도 목록에 없고 스카이 라이트도 없다). */
        const RHIStructuredBuffer* findProbeBuffer() const;
        /** @brief 프로브 갱신 · 거칠기 거르기 컴퓨트가 프로브 버퍼를 쓰는 UAV 입니다. 이번 프레임에 쓸 수 없으면(쓰는 컴퓨트가 없다 · 버퍼가 없다 · 백엔드가 UAV 를 거절했다) `kInvalidDescriptorIndex` 입니다. */
        RHIUnorderedAccessIndex getProbeUAV() const { return ( _bProbeWritable == SW_TRUE || _bReflectionFilterPending == SW_TRUE ) && _probeElementCount > 0 ? _probeBuffer._uav : kInvalidDescriptorIndex; }
        /** @brief 올린 스카이 라이트 · 실시간 반사 프로브의 거친 단계를 아직 거르지 않았으면 true 입니다. 묶음이 바뀐 프레임에 켜지고 `dispatchReflectionFilter` 가 끈다. */
        bool hasPendingReflectionFilter() const { return _bReflectionFilterPending == SW_TRUE && getProbeUAV() != kInvalidDescriptorIndex; }
        /** @brief 거칠기 거르기 컴퓨트를 기록합니다. @p pipeline 이 아직 없으면 기록하지 않고 다음 프레임에 다시 부르게 둔다. */
        void dispatchReflectionFilter( IRHIPassCommandList& cmd, const ComputePipeline& pipeline );

        /** @brief GPU 생산자가 이번 프레임에 채울 뷰 수입니다. 0 이면 디스패치할 것이 없습니다. */
        uint32 getGPUGridViewCount() const { return _gpuGridViewCount; }
        /** @brief GPU 생산자의 뷰 정보 버퍼(컴퓨트 t1)입니다. */
        const RHIStructuredBuffer& getGPUGridViewBuffer() const { return _gpuGridViewBuffer; }
        /** @brief GPU 생산자가 쓰는 그리드 버퍼(컴퓨트 u0, 그래픽스 t12)입니다. */
        const RHIStructuredBuffer& getGPUGridBuffer() const { return _gpuGridBuffer; }

        /** @brief 버퍼를 놓습니다. 디바이스가 바뀌거나 내려갈 때 부릅니다. */
        void release( IRHIDevice* pDevice );

        /**
         * @brief 씬의 활성 라이트를 GPU 원소로 모읍니다(게임 스레드).
         * @details 레지스트리(`ComponentRegistry`)만 봅니다. 주의: 모든 GameObject 를 도는 경로를 만들지 않습니다
         *          (큐브 20,000 개에서 그 훑기 한 번이 2.9ms 입니다).
         *          활성 판정은 여기서 합니다(레지스트리는 "무엇이 있나"만 압니다).
         * @note 방향광의 그림자 플래그는 `DirectionalLightComponent::findShadowCasting` 가 고른 빛 하나만 받습니다. 그림자 행렬도 같은 함수에서
         *       나옵니다. 그림자를 켠 점광과 스폿은 번호 · 정체만 @p pOutListShadowLight 에 적고, 아틀라스 슬롯은 `FrameShadowData::populateFrame` 이 나눠 줍니다.
         * @param outList 기존 내용을 지우고 채웁니다. 부르는 쪽이 프레임마다 재사용하는 버퍼여야 합니다(할당 회피).
         * @param pOutListShadowLight 비지 않으면 그림자를 켠 점광과 스폿 원소의 번호와 빛의 정체(컴포넌트 id — 아틀라스 칸 · 그림자 캐시의 열쇠)를 지우고 채웁니다.
         * @param pOutProbeElement 비지 않으면 쓸 수 있는 베이크를 가진 라이트 프로브 볼륨마다 볼륨 원소(`kLightTypeProbeVolume`, 3D 라이트 뒤)를 목록에 넣고
         *                         그 프로브들의 SH9 원소(프로브 하나가 float4 `kLightProbeFloat4Count` 개)를 모읍니다. 반사 프로브도 같은 길이다 — 볼륨 뒤에
         *                         반사 프로브 원소(`kLightTypeReflectionProbe`)를 넣고 그 옥타헤드럴 텍셀(텍셀 하나가 float4 하나)을 같은 묶음에 붙입니다.
         *                         결과는 `LightProbeElementBuilder::getElements` 다(내용이 같으면 지난 묶음). nullptr 이면 볼륨도 반사 프로브도 모으지 않습니다.
         * @param pOutListCookie 비지 않으면 쿠키 텍스처를 쓰는 빛(`LightComponent::getCookieTexturePath`)마다 원소 번호와 경로를 지우고 채웁니다. nullptr 이면
         *                       그 빛은 쿠키 없이 그려진다 — 아틀라스를 만들지 않는 경로(라이트 프로브 베이크)만 넘긴다.
         * @param pOutListRealtimeProbe 비지 않으면 실시간 갱신 볼륨(`LightProbeVolumeComponent::isRealtime`)마다 볼륨 원소(자리는 0 으로 채운 프로브 원소)를 넣고 갱신 요청을 지우고 채웁니다.
         *                              nullptr 이면 실시간 볼륨은 모으지 않습니다(갱신을 돌릴 수 없는 경로 — 미리보기와 베이크).
         * @param pSkyLight 비지 않으면 그 스카이 라이트(`SkyLightCache::update` 가 준 것)의 텍셀을 @p pOutProbeElement 묶음 끝에 붙이고 SH9 를 `getSkyLight` 에 담습니다. 라이트 원소는 넣지 않는다 —
         *                  자리는 `LightProbeElementBuilder::getSkyLight` 다. @p pOutProbeElement 가 nullptr 이면 쓰지 않습니다.
         */
        static void collectSceneLights( const Scene* pScene, vector<GPULight>& outList, vector<LocalShadowLight>* pOutListShadowLight = nullptr,
                                        LightProbeElementBuilder* pOutProbeElement = nullptr, vector<GPULightCookie>* pOutListCookie = nullptr,
                                        vector<RealtimeProbeRequest>* pOutListRealtimeProbe = nullptr, const SkyLightData* pSkyLight = nullptr );

    private:
        struct ProducerInfo;
        static const ProducerInfo& getProducerInfo( LightGridProducer producer );

        /** @brief CPU 라이트를 프레임 상한(GPU 구간을 뺀 몫)에 맞춥니다 — 넘치면 @p listViewProj 로 골라 줄이고(`cullLightsToLimit`) 한 번 경고합니다. 남은 수를 돌려줍니다. */
        uint32 limitCPULightCount( const vector<float4x4>& listViewProj );
        /** @brief 업로드 목록([CPU 라이트][GPU 구간][그림자 타일])을 만들고 라이트 버퍼를 갖춰 올립니다. 버퍼를 잡지 못하면 개수를 0 으로 돌리고 false 입니다. */
        bool uploadLightList( const RHIUploadPhase& phase, uint32 cpuCount );
        /**
         * @brief 만든 업로드 목록에서 지난번과 바뀐 구간과 GPU 구간(늘 죽은 라이트로 다시 깐다)만 올리고, 올린 내용을 기억합니다.
         *        버퍼가 새것이거나 구간 배치(CPU 수 · GPU 구간 수 · 전체 수)가 바뀌었으면 통째로 올립니다. 올린 바이트는 `RT.Light.uploadBytes` 입니다.
         */
        void uploadChangedLights( const RHIUploadPhase& phase, uint32 cpuCount );
        /** @brief 라이트 프로브 SH9 원소를 올립니다(없으면 아무것도 하지 않습니다). 쓰는 컴퓨트가 없고 지난번에 올린 묶음과 같으면 올리지 않고, 길이가 같은 새 묶음은 바뀐 구간만 올립니다. */
        void uploadProbeElements( const RHIUploadPhase& phase );
        /** @brief 올린 묶음의 거르기 일 목록을 올립니다. 일이 없으면 하지 않고 true 입니다. */
        [[nodiscard]] bool uploadFilterJobs( const RHIUploadPhase& phase, const vector<ReflectionFilterJob>& listJob );
        /** @brief 프로브 원소 · 일 목록의 업로드 결과를 기억합니다. 올렸으면 거르기를 기다리고, 못 올렸으면 묶음을 잊어 다음 프레임이 통째로 다시 낸다. */
        void rememberUploadedProbeElements( bool bUploaded );
        /**
         * @brief 원소가 @p limit 를 넘으면 뷰 절두체 밖의 빛을 빼고 중요도 순서로 골라 @p inoutListLight 를 그 자리에서 줄입니다(감사 RN-3). 넘지 않으면 그대로입니다.
         * @details 자르는 단위는 "원소 + 뒤에 붙은 꼬리 원소"(자유 모양 2D 빛의 변)라 꼬리가 중간에서 잘리지 않는다. 남은 원소는 원래 순서를 지킨다.
         *          방향광 · 전역 2D 빛은 늘 남는다. 경계 구를 가진 원소(점광 · 스폿 · 2D 빛 · 프로브)는 어느 뷰(@p listViewProj)의 절두체에도 닿지 않으면 빠지고,
         *          남은 것은 세기(색의 최댓값 × 세기, 프로브는 1) × 반경 / 카메라 깊이가 큰 쪽이 먼저다. 2D 가림막은 화면 밖에서도 화면 안으로 그림자를 드리우므로
         *          빼지 않고 빛 다음 차례다. 뷰가 없으면 절두체 판정 없이 세기 × 반경이다. 언리얼 · 유니티 HDRP 의 광원 컬링(가시성 → 중요도 예산) 자리다.
         * @param outListSourceToKept 원래 번호마다 남은 번호(빠졌으면 `constant::InvalidIndex::kUint32`). 넘지 않았으면 비운다.
         * @param inoutScratch 임시 목록(호출 사이에 쥐어 용량을 다시 쓴다)
         * @return 남은 원소 수
         */
        FUNCTION( TestCallable )
        static uint32 cullLightsToLimit( vector<GPULight>& inoutListLight, uint32 limit, const vector<float4x4>& listViewProj, vector<uint32>& outListSourceToKept, LightCullScratch& inoutScratch );

    private:
        RHIStructuredBuffer                  _buffer;
        RHIStructuredBuffer                  _cpuGridBuffer;                           ///< CPU 생산자의 그리드 단어(동적, t12)
        RHIStructuredBuffer                  _gpuGridBuffer;                           ///< GPU 생산자의 그리드 단어(기본 힙 UAV, t12 · 컴퓨트 u0)
        RHIStructuredBuffer                  _gpuGridViewBuffer;                       ///< GPU 생산자의 뷰 정보(float4 × SW_LIGHT_GRID_VIEW_FLOAT4_COUNT, 컴퓨트 t1)
        RHIStructuredBuffer                  _filterJobBuffer;                         ///< 거칠기 거르기 일(float4 × SW_REFLECTION_FILTER_JOB_FLOAT4_COUNT, 컴퓨트 t0)
        RHIStructuredBuffer                  _probeBuffer;                             ///< 라이트 프로브 SH9 · 반사 프로브 텍셀(float4, t13)
        shared_ptr<const LightProbeElements> _pListProbeElement;                       ///< 이번 프레임의 프로브 원소(`populate` 가 담고 `update` 가 올린다)
        shared_ptr<const LightProbeElements> _pListUploadedProbeElement;               ///< 프로브 버퍼에 들어 있는 묶음(프로브 갱신 컴퓨트가 쓰지 않은 것만. 쥐고 있어 같은 주소의 다른 묶음이 생기지 않는다)
        uint32                               _probeElementCount{ 0 };                  ///< 이번 프레임에 올린 프로브 원소 수(0 이면 프로브 버퍼를 걸지 않는다)
        uint8                                _bProbeWritable{ SW_FALSE };              ///< 이번 프레임에 실시간 볼륨의 갱신이 프로브 버퍼를 쓴다(`populate`)
        uint8                                _bReflectionFilterPending{ SW_FALSE };    ///< 올린 묶음의 거르기 일이 남았다(`hasPendingReflectionFilter`)
        LightGridProducer                    _gridProducer{ LightGridProducer::None }; ///< 이번 프레임에 그리드 버퍼를 채운 쪽
        /// @brief 백엔드가 라이트 버퍼의 UAV 를 거절했습니다(다시 잡아 봐야 같다 — 오류도 한 번만).
        uint8                       _bUAVDenied{ SW_FALSE };
        uint8                       _bProbeUAVDenied{ SW_FALSE };        ///< 프로브 버퍼의 UAV 를 백엔드가 거절했다(한 번만 알리고 다시 잡지 않는다)
        vector<GPULight>            _listLightScratch;                   ///< 이번 프레임의 CPU 라이트(`populate` 가 담고 `update` 가 상한을 맞춰 올린다)
        vector<uint32>              _listSourceToUploaded;               ///< 상한을 넘은 프레임의 목록 번호 → 올라간 번호(넘지 않았으면 비었다 — 번호가 그대로다)
        LightCullScratch            _cullScratch;                        ///< 상한을 넘은 프레임의 빛 고르기 임시 목록(`cullLightsToLimit`)
        vector<GPULight>            _listTileScratch;                    ///< 이번 프레임의 그림자 타일 원소(`populate` 가 담는다)
        vector<GPULight>            _listMaskScratch;                    ///< 이번 프레임의 마스크 볼륨 원소(`populate` 가 담는다, 타일 뒤에 붙는다)
        vector<GPULight>            _listUploadScratch;                  ///< CPU 라이트 · GPU 구간(죽은 라이트) · 그림자 타일을 이어 붙여 한 번에 업로드하는 임시 버퍼(프레임마다 다시 쓴다)
        vector<GPULight>            _listUploadedLight;                  ///< 라이트 버퍼에 지난번에 올린 내용(바뀐 구간만 올리려고 견준다 — `_listUploadScratch` 와 바꿔 쓴다)
        vector<RHIBufferCopyRegion> _listScratchRegion;                  ///< 바뀐 구간 조각(라이트 · 프로브가 프레임마다 다시 쓴다)
        uint64                      _uploadedProbeBufferGeneration{ 0 }; ///< `_pListUploadedProbeElement` 를 올린 프로브 버퍼의 세대 번호
        uint64                      _uploadedLightBufferGeneration{ 0 }; ///< `_listUploadedLight` 를 올린 버퍼의 세대 번호(`RHIStructuredBuffer::_generation` — 다시 만들어졌으면 통째로 올린다)
        uint32                      _uploadedCPUCount{ 0 };              ///< `_listUploadedLight` 의 CPU 라이트 수(구간 배치가 바뀌면 통째로 올린다)
        uint32                      _uploadedGPULightCount{ 0 };         ///< `_listUploadedLight` 의 GPU 구간 슬롯 수
        vector<LightGrid>           _listGrid;                           ///< 뷰마다의 라이트 그리드(CPU 생산자, 저장소를 프레임마다 다시 쓴다)
        vector<uint32>              _listGridWordScratch;                ///< 뷰마다의 그리드 단어를 이어 붙인 업로드 임시 버퍼(CPU 생산자)
        vector<float4>              _listGridViewScratch;                ///< 뷰마다의 뷰 정보(GPU 생산자)
        vector<uint32>              _listGridBase;                       ///< 뷰마다 그리드의 첫 단어(없으면 constant::InvalidIndex::kUint32)
        uint32                      _count{ 0 };                         ///< 셰이더가 보는 라이트 수 = CPU 라이트 + GPU 구간
        uint32                      _cpuCount{ 0 };                      ///< 올라간 CPU 라이트 수(= GPU 구간의 첫 번호)
        uint32                      _gpuLightCount{ 0 };                 ///< 받은 GPU 구간의 슬롯 수
        uint32                      _maskVolumeFirst{ 0 };               ///< 올린 버퍼 안 마스크 볼륨의 첫 원소
        uint32                      _maskVolumeCount{ 0 };               ///< 올린 마스크 볼륨 수(못 올렸으면 0)
        uint32                      _gpuGridViewCount{ 0 };              ///< GPU 생산자가 이번 프레임에 채울 뷰 수
    };
} // namespace sw
