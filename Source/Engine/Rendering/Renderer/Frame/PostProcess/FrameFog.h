/**
 * @file FrameFog.h
 * @brief 안개와 볼륨 안개(fog.hlsl · volumetric_fog.hlsl)입니다 — 이번 프레임의 안개 상수와 볼륨 안개의 상태 · froxel 패스 상수 · 지역 안개 볼륨 버퍼.
 * @details 안개 패스(`Fog`)와 froxel 패스 둘(`VolumetricFog` · `VolumetricFogIntegrate`)은 다른 풀스크린 패스처럼 렌더러의 패스 실행이 그리고,
 *          여기서는 그 패스들이 읽을 값을 준다. 렌더러가 소유한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

#include "shared/sky/local_fog_volume_data.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RenderDiagnosticsPolicy;
    struct FogSettings;
    struct LocalFogVolumeDrawData;
    struct SmokeHoleDrawData;
    struct VolumetricFogSettings;
    class IRHIDevice;
    class RHIUploadPhase;

    /**
     * @brief 주 시점의 볼륨 안개가 이번 프레임에 어떤 상태인지 — 켜졌거나 왜 꺼졌는지입니다(에디터 · 자동화가 이유를 보인다).
     * @details 볼륨을 못 켜면 같은 안개 패스가 평범한 안개로 그린다. 그 그림을 "볼륨 안개가 된다" 로 오인하지 않게 이유를 값으로 낸다(언리얼 Volumetric Fog 의 Show 플래그 · 경고와 같은 자리).
     */
    ENUM()
    enum class FogVolumeState : uint8
    {
        NoFog           ENUMERATOR( DisplayName = "No fog in this scene. Add a Fog component to see volumetric fog." ),                                                                                             ///< 씬에 안개(`FogComponent` · 물속)가 없다
        Disabled        ENUMERATOR( DisplayName = "Volumetric fog is off in the fog settings, so plain fog is drawn. Turn on Volumetric in the Fog component." ),                                                   ///< 안개 설정이 볼륨 안개를 켜지 않았거나 엔진 설정(`VolumetricFogSettings::_bVolumetric`)이 껐다
        Underwater      ENUMERATOR( DisplayName = "The camera is under water. Underwater fog has no volume." ),                                                                                                     ///< 물속 안개는 볼륨이 없다
        NoDevice        ENUMERATOR( DisplayName = "The renderer has no device this frame, so nothing is drawn." ),                                                                                                  ///< 디바이스가 없다(그리지 않는 프레임)
        MissingPipeline ENUMERATOR( DisplayName = "Volumetric fog is on but the render pipeline has no froxel pass or its shader is missing, so plain fog is drawn. Check the pipeline and the shader cook log." ), ///< 파이프라인에 froxel 패스(VolumetricFog)가 없거나 그 PSO 가 없다
        BufferFailed    ENUMERATOR( DisplayName = "Volumetric fog is on but its froxel targets do not match the froxel grid, so plain fog is drawn. See the log." ),                                                ///< froxel 첨부 크기가 셰이더의 격자(SW_FOG_VOLUME_DIM_*)와 다르다
        Active          ENUMERATOR( DisplayName = "Volumetric fog is on: the light-scattering volume is drawn in the main view." ),                                                                                 ///< froxel 패스가 돌고 안개 패스가 볼륨을 읽는다
    };

    /**
     * @class FrameFog
     * @brief 프레임 안개 상태와 볼륨 안개의 상수입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class SW_API FrameFog
    {
    public:
        /**
         * @brief 이번 프레임의 안개를 셰이더 상수 모양으로 둔 것입니다(`g_FogColorDensity` · `g_FogHeightParams` · `g_FogInscatter` · `g_FogVolumeParams`, 배치는 `FogSettings` 머리 주석).
         * @details 볼륨 안개 값(`_volumeParams`)의 x 는 안개 패스가 뷰마다 덮는다 — 이 뷰에서 froxel 패스가 돌았을 때만 1 이다(추가 뷰는 볼륨을 계산하지 않는다).
         */
        struct State
        {
            float4 _colorDensity{};                 ///< rgb 안개 색, w 밀도
            float4 _heightParams{};                 ///< x 높이 감쇠, y 기준 높이, z 시작 거리, w 최대 불투명도
            float4 _inscatter{};                    ///< rgb 방향광 산란 색 × 세기, w 지수
            float4 _volumeParams{};                 ///< x 볼륨 안개를 켠 1 · 끈 0, y 볼륨 거리, z 산란 배율, w 이방성
            uint8  _bVolumetric{ SW_FALSE };        ///< 설정이 볼륨 안개를 켰다(froxel 패스가 도는지는 `FrameFog::needsVolume` · 패스 고르기)
            uint8  _bVolumetricShadows{ SW_FALSE }; ///< 볼륨 안개가 방향광 그림자 맵을 읽는다(`FogSettings::_bVolumetricShadows`)
        };

        REFLECT_BODY( DevReflect );
        FrameFog()                             = default;
        FrameFog( const FrameFog& )            = delete;
        FrameFog& operator=( const FrameFog& ) = delete;

        /** @brief 이번 프레임의 안개를 정합니다. 씬 직접 경로와 패킷 경로가 같은 규칙으로 부릅니다. */
        void applyFrameFog( bool bHasFog, const FogSettings& fog );
        /**
         * @brief 볼륨 안개의 이번 프레임 상태와 froxel 패스의 품질 값을 정합니다. 기록 전에 부릅니다(`applyFrameFog` 뒤).
         * @param bHasDevice     이번 프레임에 그릴 디바이스가 있다
         * @param bPipelineReady 파이프라인에 froxel 패스가 있고 그 PSO 가 있다 — 없으면 오류를 한 번 남기고 평범한 안개로 그린다(같은 패스의 꺼진 상태다).
         * @param config         품질 값(`EngineConfig::_render._volumetricFog`)
         */
        void prepareVolumetricFog( bool bHasDevice, bool bPipelineReady, const VolumetricFogSettings& config );
        /**
         * @brief (셋업) 이번 프레임 지역 안개 볼륨 가운데 주 시점 화면에 걸린 것을 @p maxCount(`VolumetricFogSettings::_maxLocalVolumeCount`)까지 구조 버퍼에 올리고, 그 뒤에 연막 구멍을 잇습니다.
         * @details `prepareVolumetricFog` 뒤에 부른다 — 볼륨 안개가 돌지 않는 프레임은 올리지 않는다. 올린 수는 `makeTemporalParams` 로 간다(0 이면 셰이더가 버퍼를 읽지 않는다).
         * @param inoutListHole 상한(`kMaxSmokeHoleCount`)을 넘으면 옅어진 것부터 버려 줄인다
         */
        void uploadLocalVolumes( const RHIUploadPhase& phase, const vector<LocalFogVolumeDrawData>& listVolume, vector<SmokeHoleDrawData>& inoutListHole, const float4x4& mainViewProj, uint32 maxCount );
        /** @brief 버퍼를 놓습니다. */
        void release( IRHIDevice* pDevice );
        /** @brief froxel 주입이 읽는 지역 안개 볼륨 버퍼(volumetric_fog.hlsl `g_SwLocalFogVolumes`)입니다. 볼륨 원소 뒤에 연막 구멍이 이어진다. */
        const RHIStructuredBuffer& getLocalVolumeBuffer() const { return _volumeBuffer; }
        /** @brief 이번 프레임에 안개(`FogComponent` · 물속)가 있으면 true 입니다. 기록 전에 정하고 패스는 읽기만 합니다. */
        bool hasFrameFog() const { return _bHasFrameFog == SW_TRUE; }
        /** @brief 이번 프레임의 안개 상수입니다. `hasFrameFog` 가 false 면 값이 비어 있습니다. */
        const State& getFrameFog() const { return _frameFog; }
        /** @brief 이번 프레임의 볼륨 상태(켜졌거나 왜 꺼졌는지)입니다. `prepareVolumetricFog` 가 정한다. */
        FogVolumeState getVolumeState() const { return _volumeState; }
        /**
         * @brief froxel 주입 패스의 `g_FogVolumeTemporal` 입니다 — (기록 비율, 방향광 그림자 표본 수, 지역 안개 볼륨 수, 연막 구멍 수).
         * @param bHistoryReadable 지난 froxel 기록을 읽을 수 있다(처음 · 컷 · 쉬던 패스를 다시 켠 첫 프레임은 false — 기록 비율 0 으로 이번 표본만 남는다)
         */
        float4 makeTemporalParams( bool bHistoryReadable ) const;
        /** @brief froxel 기록 비율(`VolumetricFogSettings::_historyWeight`)입니다. froxel 패스가 기록에 적어 정착 조건 `RenderHistoryConvergence` 가 읽는다(`FrameGraphExecutor::declarePassHistoryWeight`). */
        float32 getHistoryWeight() const { return _historyWeight; }
        /** @brief 한 프레임에 올리는 연막 구멍의 상한입니다(froxel 마다 훑는 수). */
        static constexpr uint32 kMaxSmokeHoleCount = 64;
        /**
         * @brief 안개 패스의 진단 상수(`g_FogDebugParams` — x 보기 번호, y 단면 조각, z 비교 경계 uv.x)입니다. 진단 정책의 보기 · 단면 칸을 읽습니다.
         * @param bVolume 이 뷰가 볼륨을 읽는지(froxel 패스가 이 뷰에서 돌았는지). 아니면 진단 보기를 끈다 — 읽을 볼륨이 없다.
         * @param policy  이번 프레임의 진단 정책(`RenderDiagnostics::get`)
         */
        static float4 makeDebugParams( bool bVolume, const RenderDiagnosticsPolicy& policy );
        /** @brief 주 렌더러가 마지막으로 낸 볼륨 상태입니다(게임 스레드 · 에디터 · 감시 값이 읽는다). 아직 그리지 않았으면 `NoFog` 입니다. */
        static FogVolumeState getLastMainVolumeState();
        /** @brief 주 렌더러가 프레임을 그린 뒤 그 상태를 올립니다(렌더 스레드 하나가 쓴다 — 미리보기 렌더러는 올리지 않는다). */
        static void publishMainVolumeState( FogVolumeState state );

    private:
        /** @brief 이번 프레임에 froxel 패스가 돌 이유가 있으면 true 입니다(안개가 있고 볼륨을 켰고 물속이 아니다). 패스 고르기(`ViewPassSceneState::_bVolumetricFog`)가 읽는다. */
        FUNCTION( TestCallable )
        bool needsVolume() const { return _bHasFrameFog == SW_TRUE && _frameFog._bVolumetric == SW_TRUE; }

    private:
        /** @brief 지역 안개 볼륨 구조 버퍼의 원소 하나입니다. 칸은 셰이더와 함께 컴파일하는 local_fog_volume_data.hlsli 에 있다. */
        using GPULocalFogVolume = shadermath::LocalFogVolumeData;

        State                     _frameFog{};
        float32                   _historyWeight{ 0.0f }; ///< `VolumetricFogSettings::_historyWeight`
        vector<GPULocalFogVolume> _listUploadScratch{};   ///< 이번 프레임 올릴 원소(화면에 걸린 볼륨을 상한까지, 그 뒤에 연막 구멍)
        RHIStructuredBuffer       _volumeBuffer{};
        uint32                    _shadowSampleCount{ 0 }; ///< `VolumetricFogSettings::_shadowSampleCount` — 설정이 그림자를 끄면 0
        uint32                    _localVolumeCount{ 0 };  ///< 이번 프레임 올린 지역 안개 볼륨 수(`g_FogVolumeTemporal.z`)
        uint32                    _smokeHoleCount{ 0 };    ///< 볼륨 원소 뒤에 올린 연막 구멍 수(`g_FogVolumeTemporal.w`)
        uint8                     _bHasFrameFog{ SW_FALSE };
        FogVolumeState            _volumeState{ FogVolumeState::NoFog };
    };
} // namespace sw
