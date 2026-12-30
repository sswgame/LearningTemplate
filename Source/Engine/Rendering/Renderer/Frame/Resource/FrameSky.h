/**
 * @file FrameSky.h
 * @brief 이번 프레임의 하늘입니다 — 씬의 하늘 값을 셰이더 상수로 바꾸고, HDRI 하늘 텍스처를 빌린다. 하늘 · 구름 패스(SkyPassExecutor.cpp)와 실시간 프로브 갱신이 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/World/Environment/Sky/SkyGradient.h"

namespace sw
{
    class EngineConstantValues;
    class Texture2D;

    /**
     * @brief 이번 프레임의 하늘을 셰이더 상수 모양으로 둔 것입니다(`g_SkyZenith` · `g_SkyHorizon` · `g_SkyGround`, 배치는 `SkyGradient` 머리 주석).
     * @details 씬에 하늘이 없으면 `FrameSky::hasSky` 가 false 이고 스카이 패스가 그리지 않는다 — 배경은 SceneColor 클리어 색이다(기본 하늘로 대신 칠하지 않는다).
     */
    struct FrameSkyState
    {
        float4 _zenithExponent{};  ///< rgb 천정 색, w 지평선 지수
        float4 _horizon{};         ///< rgb 지평선 색
        float4 _groundIntensity{}; ///< rgb 땅 색, w 세기
        // 대기 산란 모드(`SkyMode::Atmosphere`)와 구름 층의 상수다. 배치는 `SkyAtmosphere` · `SkyClouds` 머리 주석과 sky.hlsl 머리 주석.
        float4            _atmosphereRayleigh{}; ///< rgb 레일리 산란 계수(1/km), w 대기 모드면 1 · 그러데이션이면 0
        float4            _atmosphereMie{};      ///< x 미 산란 계수(1/km), y 미 규모 높이(km), z 미 이방성, w 해 복사휘도 배율(해 색에 곱한다)
        float4            _atmosphereGeometry{}; ///< x 행성 반지름(km), y 대기 두께(km), z 눈 고도(km), w 해 원반 각 반지름(라디안)
        float4            _cloudShape{};         ///< x 덮는 비율, y 층 고도(km), z 노이즈 배율(1/km), w 최대 불투명도
        float4            _cloudWind{};          ///< xy 바람 방향 단위 벡터(xz 평면), z 바람 속도(km/s), w 경계 부드러움
        float4            _cloudColor{};         ///< rgb 구름 색, w 구름의 종류(`SkyCloudMode` 값)
        float4            _cloudVolume{};        ///< x 볼륨 층 두께(km), y 소멸 계수(1/km), z 기록 비율(뷰의 기록이 있을 때), w 걸음 수
        float4            _cloudSun{};           ///< rgb 구름이 받는 해 복사휘도의 배율(대기 모드는 투과율 × 해 배율, 그 밖은 1), w 산란 옥타브 수
        float4            _cloudAmbient{};       ///< rgb 구름이 받는 하늘빛(위 반구 평균의 등방 산란 몫), w 층 바닥에서 가리는 비율
        float4            _cloudGround{};        ///< rgb 땅에서 반사해 올라오는 빛(등방 산란 몫), w 산란 옥타브마다 이어지는 몫
        SkyLightConstants _skyLight{};           ///< 스카이 라이트의 프로브 버퍼 자리와 확산 SH9(`LightProbeElementBuilder::getSkyLight`)
    };

    /** @class FrameSky @brief 이번 프레임 하늘의 주인입니다(파일 머리말 참고). 기록 전에 정하고 패스는 읽기만 합니다. 렌더 스레드만 만집니다. */
    class FrameSky
    {
    public:
        FrameSky()                             = default;
        FrameSky( const FrameSky& )            = delete;
        FrameSky& operator=( const FrameSky& ) = delete;

        /** @brief 이번 프레임의 하늘을 정합니다. HDRI 하늘의 경로가 바뀌면 그 텍스처의 로드를 청합니다(워커가 읽는다). */
        void applyFrameSky( bool bHasSky, const SkyGradient& sky, const SkyLightConstants& skyLight );
        /** @brief 하늘 · 구름 · 스카이 라이트의 엔진 상수(`g_Sky*`)를 프레임 시드 @p outValues 에 씁니다. */
        void writeEngineConstants( EngineConstantValues& outValues ) const;
        /** @brief HDRI 텍스처의 참조를 놓습니다. 다음 `applyFrameSky` 가 새 디바이스에 다시 청한다(경로를 비워 다르게 본다). */
        void release();

        /** @brief 이번 프레임의 씬에 하늘이 있으면 true 입니다. */
        bool hasSky() const { return _bHasSky == SW_TRUE; }
        /** @brief 볼륨 구름이 있는 하늘이면 true 입니다. */
        bool hasVolumetricClouds() const { return hasSky() && _source._clouds._mode == SkyCloudMode::Volumetric; }
        /** @brief 대기 산란 하늘이면 true 입니다. */
        bool hasAtmosphere() const { return hasSky() && _source._mode == SkyMode::Atmosphere; }
        /** @brief 하늘의 원본 값입니다(실시간 프로브 갱신이 하늘 SH 를 투영한다). `hasSky` 가 false 면 기본값이다. */
        const SkyGradient& getSource() const { return _source; }
        /** @brief 셰이더 상수 모양의 값입니다. `hasSky` 가 false 면 0 이다. */
        const FrameSkyState& getConstants() const { return _constants; }
        /** @brief 다 읽힌 HDRI 하늘 텍스처입니다. HDRI 하늘이 아니거나 읽는 중이면 nullptr 입니다. */
        const Texture2D* findReadyHdri() const;

    private:
        SkyGradient   _source{};
        FrameSkyState _constants{};
        hashed_string _hdriPath{}; ///< 지금 쥔 HDRI 하늘 텍스처의 경로. 비었으면 쥔 것이 없다
        TextureHandle _hdriLoad{}; ///< HDRI 하늘 텍스처의 로드 핸들(참조를 쥔다)
        uint8         _bHasSky{ SW_FALSE };
    };
} // namespace sw
