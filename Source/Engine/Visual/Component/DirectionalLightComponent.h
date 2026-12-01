/**
 * @file DirectionalLightComponent.h
 * @brief 씬의 주광(directional key light)입니다. 방향 · 색 · 그림자 볼륨을 선언으로 다룹니다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Visual/Component/LightComponent.h"
#include "Engine/Visual/LightShadowSettings.h"

namespace sw
{
    class GameObjectManager;
    struct RenderSettings;

    /**
     * @brief 방향광 그림자 캐스케이드 하나입니다 — 기준 볼륨의 NDC xy 를 이 캐스케이드의 NDC 로 옮기는 배율 · 이동과, 이 캐스케이드가 맡는 카메라 깊이의 끝입니다.
     * @details 캐스케이드는 모두 같은 빛 회전과 같은 깊이 구간을 쓰므로 기준 볼륨과는 xy 의 배율 · 이동만 다르다(`x_c = x_b · scale + offset`).
     *          그래서 셰이더는 기준 행렬 하나(`g_LightViewProj`)로 투영한 뒤 캐스케이드마다 float4 하나만 더 읽는다.
     */
    struct DirectionalShadowCascade
    {
        /// @brief 끝이 없는 캐스케이드의 깊이 끝입니다(직교 카메라 · 고정 볼륨 — 깊이로 고르지 않는다).
        static constexpr float32 kUnboundedDepth = 1.0e30f;

        float32 _scale{ 1.0f };                 ///< 기준 볼륨 폭 / 이 캐스케이드 폭(1 이상)
        float32 _offsetX{ 0.0f };               ///< NDC x 이동
        float32 _offsetY{ 0.0f };               ///< NDC y 이동
        float32 _splitDepth{ kUnboundedDepth }; ///< 이 캐스케이드가 맡는 카메라 뷰 깊이(m)의 끝 — 셰이더는 클립 w 로 비교한다
        float32 _texelWorldSize{ 0.0f };        ///< 이 캐스케이드 텍셀 하나의 월드 길이(m)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 방향광 그림자 투영 하나입니다 — 행렬과, 바이어스를 월드 단위로 환산하는 데 필요한 볼륨 크기, 그리고 캐스케이드들입니다.
     * @details 바이어스를 NDC 상수로 두면 볼륨이 커질수록 월드 길이도 커진다 — 깊이 360 m 볼륨에서 0.02 는 7.2 m 라, 받는 면 위 2.5 m 미만의
     *          물체(벤치 · 레일)는 그림자가 통째로 사라지고 나무 그림자는 밑동에서 떨어진다. 그래서 바이어스는 텍셀 수로 정하고 이 크기로 환산한다
     *          (유니티 URP 의 Depth · Normal Bias, 언리얼 CSM 의 캐스케이드별 바이어스와 같은 자리).
     *
     *          `_viewProj` 는 모든 캐스케이드를 덮는 기준 볼륨이다(캐스케이드 하나면 그 캐스케이드 그대로). 셰이더의 `g_LightViewProj` 이자
     *          그림자 컬링의 절두체다. 캐스케이드 c 를 그리는 행렬은 `computeCascadeViewProj( c )` 다.
     */
    struct SW_API DirectionalShadowProjection
    {
        static constexpr uint32 kMaxCascade = 4; ///< 셰이더 칸(`shaderslot::kShadowCascadeMax`)과 같아야 한다 — .cpp 의 static_assert 가 지킨다(게임이 보는 헤더는 셰이더 칸 헤더를 모른다)

        float4x4                 _viewProj{};
        float4x4                 _lightView{};     ///< 빛 공간(볼륨 상자를 측정하는 축) — 컬링 합집합이 같은 축에서 상자를 넓힌다
        float3                   _lightSpaceMin{}; ///< 기준 볼륨의 빛 공간 상자(x · y · 깊이)
        float3                   _lightSpaceMax{};
        float32                  _texelWorldSize{ 0.0f }; ///< 기준 볼륨을 `_resolution` 으로 그렸을 때 텍셀 하나의 월드 길이(m) — 가로 · 세로 중 큰 쪽
        float32                  _depthRange{ 1.0f };     ///< 깊이 구간 길이(m) — far - near(모든 캐스케이드가 같다)
        uint32                   _resolution{ 1 };        ///< 캐스케이드 타일 한 변의 텍셀 수
        uint32                   _cascadeCount{ 1 };
        float32                  _fadeStartDepth{ DirectionalShadowCascade::kUnboundedDepth }; ///< 그림자가 옅어지기 시작하는 카메라 뷰 깊이(m) — 마지막 캐스케이드 끝에서 0 이 된다. 끝없음이면 옅어지지 않는다(`g_ShadowCascadeLayout.w`)
        float32                  _sourceAngle{ 0.0f };                                         ///< 빛 원천의 시직경(라디안, `LightShadowSettings::_sourceSize` 를 바꾼 값) — PCSS 반그림자 폭(`ShadowFilter::computeDirectionalPenumbraScale`)
        DirectionalShadowCascade _arrCascade[kMaxCascade]{};

        /** @brief 셰이더의 `g_ShadowParams` 입니다 — x 깊이 바이어스(NDC) · y 그늘 세기 · z 노멀 오프셋(m) · w 텍셀 하나의 UV 폭(타일 기준). 캐스케이드 c 의 x · z 는 이 값 ÷ 배율입니다. */
        float4 computeShaderParams() const;
        /** @brief 셰이더의 `g_ShadowCascade<c>` 입니다 — (배율, 이동 x, 이동 y, 깊이 끝). */
        float4 computeCascadeShaderValue( uint32 cascadeIndex ) const;
        /** @brief 캐스케이드 c 를 자기 타일에 그리는 뷰-투영입니다 — 기준 행렬 뒤에 NDC xy 배율 · 이동을 곱한 것(깊이는 그대로)입니다. */
        float4x4 computeCascadeViewProj( uint32 cascadeIndex ) const;
        /**
         * @brief 그림자 거리 끝에서 옅어지기 시작하는 깊이입니다 — 그림자 구간(@p nearDepth ~ @p endDepth)의 끝 @p fadeFraction 몫에서 그림자가 1 → 0 으로 옅어진다.
         * @details 언리얼 `ShadowDistanceFadeoutFraction` 과 같은 자리다 — 그림자 거리 끝이 칼로 자른 줄로 보이지 않게 한다. 몫이 0 이하 · 끝이 없는 구간이면 끝없음(옅어지지 않음)이다.
         */
        static float32 computeFadeStartDepth( float32 nearDepth, float32 endDepth, float32 fadeFraction );
    };
} // namespace sw

namespace sw
{
    /**
     * @class DirectionalLightComponent
     * @brief 방향광 하나입니다. 빛 방향은 이 컴포넌트의 월드 트랜스폼에서 나옵니다.
     * @details 주광의 방향 · 색 · 세기와 그림자 직교 볼륨(`_shadowExtent`)을 씬이 정합니다. 카메라가 CameraComponent 로
     *          선언되듯 빛도 컴포넌트로 선언합니다. 볼륨을 카메라가 보는 곳에 맞추려면 `_shadowViewDistance` 를 줍니다(`computeShadowProjectionForView`).
     *          그림자를 드리우는 방향광은 씬이 하나 고르고(`DirectionalLightComponent::findShadowCasting`) 그 빛이 그림자 아틀라스의 캐스케이드 칸을 받습니다.
     * @note 방향은 기본 방향(위에서 비스듬히)을 이 컴포넌트의 월드 회전으로 돌린 것입니다(`LightComponent` 의 방향 규약).
     *       회전이 없는 루트면 기본 방향 그대로이고, 부모가 돌면 따라 돕니다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Directional Light", Tooltip = "Scene key light and shadow volume", Meta = "Icon=LightDirectional, IconColor=Light, Billboard" )
    class SW_API DirectionalLightComponent : public LightComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 위에서 비스듬히 오는 주광의 방향입니다(고도 약 62°) — 코드가 만드는 주광(초상 스튜디오 · 스트레스 무대)이 함께 쓴다. `setLocalLightDirection` 에 넣는다. */
        static constexpr float3 kSlantedKeyDirection{ -0.35f, -0.85f, -0.25f };

        /**
         * @brief 씬의 주광입니다 — 켜져 있는 방향광 가운데 가장 밝은 것(같으면 컴포넌트 번호가 작은 것). 없으면 nullptr 이고, 렌더러가 기본값으로 폴백합니다.
         * @details 카메라와 달리 캐시하지 않고 그때그때 찾습니다(빛 레지스트리만 봅니다). 비용이 빛의 수에 비례하고 씬 크기와 무관합니다.
         */
        [[nodiscard]] static DirectionalLightComponent* findActive( const GameObjectManager* pObjectManager );
        /**
         * @brief 그림자 맵을 가져가는 방향광입니다 — 켜져 있고 그림자를 드리우는 방향광 가운데 가장 밝은 것(같으면 컴포넌트 번호가 작은 것). 없으면 nullptr 입니다.
         * @details 그림자 행렬을 만드는 쪽과 그림자 플래그를 싣는 쪽(`collectSceneLights`)이 둘 다 이것을 부릅니다. 주의: 둘이 따로 고르면 주광이 그림자를 끄고
         *          다른 빛이 켤 때 행렬은 비고 플래그는 뒤의 빛에 붙어, 그림자를 드리우는 빛에 그림자가 지지 않는다. 방향 · 색 · 앰비언트는 그대로 주광에서 옵니다.
         */
        [[nodiscard]] static DirectionalLightComponent* findShadowCasting( const GameObjectManager* pObjectManager );

        /** @brief 기본 주광 값으로 만듭니다. */
        DirectionalLightComponent();
        /** @brief 기본 소멸자입니다. */
        ~DirectionalLightComponent() override = default;

        /** @brief 빛이 나아가는 방향(정규화)입니다 — 로컬 앞(+Z)을 월드 회전으로 돌린 것이라 회전이 곧 방향이다(피치 = 고도, 요 = 방위). */
        float3 getLightDirection() const;

        /** @brief 환경광 세기입니다. */
        float32 getAmbient() const { return _ambient; }
        /** @brief 환경광 세기를 설정합니다. */
        void setAmbient( float32 ambient );

        /** @brief 그림자 직교 볼륨의 한 변 절반입니다. 씬을 덮을 만큼 커야 합니다. */
        float32 getShadowExtent() const { return _shadowExtent; }
        /** @brief 그림자 직교 볼륨 크기를 설정합니다. */
        void setShadowExtent( float32 extent );

        /** @brief 그림자 카메라를 원점에서 얼마나 뒤로 뺄지입니다. */
        float32 getShadowDistance() const { return _shadowDistance; }
        /** @brief 그림자 카메라 거리를 설정합니다. */
        void setShadowDistance( float32 distance );

        /** @brief 그림자를 드리우면 true 입니다. */
        bool castsShadow() const override { return _bCastShadow == SW_TRUE; }
        /** @brief 그림자 사용 여부를 설정합니다. */
        void setCastShadow( bool bCastShadow );

        /** @brief 원근 카메라에 맞출 때 쓸 캐스케이드 수(1~4)입니다. 직교 카메라 · 고정 볼륨은 늘 하나입니다. */
        uint32 getShadowCascadeCount() const { return _shadowCascadeCount; }
        /** @brief 캐스케이드 수를 설정합니다(1~4 로 자릅니다). */
        void setShadowCascadeCount( uint32 count );

        /** @brief 그림자 거리 끝에서 옅어지는 몫(0 ~ 1, 0 = 칼로 자른 끝)입니다. 카메라에 맞춘 원근 볼륨만 읽습니다. */
        float32 getShadowFadeFraction() const { return _shadowFadeFraction; }
        /** @brief 옅어지는 몫을 설정합니다(0 ~ 1 로 자릅니다). */
        void setShadowFadeFraction( float32 fraction );

        /** @brief 이 라이트의 그림자 view-projection 행렬을 만듭니다. */
        float4x4 computeShadowViewProj() const;
        /** @brief 고정 볼륨(원점 둘레 반경 `_shadowExtent`)의 그림자 투영입니다. `shadowMapResolution` 은 그림자 맵(타일) 한 변의 텍셀 수입니다. */
        DirectionalShadowProjection computeShadowProjection( uint32 shadowMapResolution ) const;
        /**
         * @brief 카메라 뷰-투영에 맞춘 그림자 투영입니다. `_shadowViewDistance` 가 0 이면 고정 볼륨(`computeShadowProjection`)입니다.
         * @details 볼륨 = 카메라 절두체(가까운 면에서 `_shadowViewDistance` 까지) ∩ 받는 높이 띠(`_shadowReceiverMinHeight` ~ `_shadowReceiverMaxHeight`,
         *          두 값이 같으면 띠 없음)를 감싸는 경계 구의 빛 공간 정사각형이다(언리얼 CSM · 유니티 Stable Fit). 구의 반지름은 카메라가 돌아도
         *          그대로라 회전 중에 볼륨 크기가 튀지 않는다. 지름은 양자 단위로 올리고 원점은 텍셀 격자에 스냅한다. 빛 쪽 깊이는 `_shadowDistance` 만큼
         *          당겨 화면 밖 · 띠 위의 가리는 물체를 담는다. 직교 탑다운 카메라는 절두체가 수백 m 깊이라 띠가 없으면 볼륨이 바닥 몇 배로 커진다.
         *
         *          원근 카메라는 절두체를 카메라 깊이로 `min( maxCascadeCount, _shadowCascadeCount )` 개로 나눠(로그 · 균등을 섞은 분할) 캐스케이드마다
         *          따로 맞춘다. 직교 카메라는 깊이가 텍셀 크기를 바꾸지 않으므로 늘 하나다.
         * @param shadowMapResolution 캐스케이드 타일 한 변의 텍셀 수
         * @param renderConfig        렌더 정책(캐스케이드 분할의 로그 몫 `_shadowCascadeSplitLambda` — Config/Engine/EngineConfig.json). 형식을 따로 받아 숫자 인자와 자리가 섞이지 않는다
         * @param maxCascadeCount     아틀라스가 내준 캐스케이드 칸 수(1 이면 캐스케이드 없음)
         */
        DirectionalShadowProjection computeShadowProjectionForView( const float4x4& cameraViewProj, uint32 shadowMapResolution, const RenderSettings& renderConfig, uint32 maxCascadeCount = 1 ) const;

        /** @brief 볼륨을 카메라에 맞출 때 카메라에서 측정한 그림자 거리입니다. 0 이면 고정 볼륨입니다. */
        float32 getShadowViewDistance() const { return _shadowViewDistance; }
        /** @brief 그림자 거리를 설정합니다(0 = 고정 볼륨). */
        void setShadowViewDistance( float32 distance );
        /** @brief 그림자를 받는 높이 띠의 아래 끝입니다. */
        float32 getShadowReceiverMinHeight() const { return _shadowReceiverMinHeight; }
        /** @brief 그림자를 받는 높이 띠의 위 끝입니다. */
        float32 getShadowReceiverMaxHeight() const { return _shadowReceiverMaxHeight; }
        /** @brief 그림자를 받는 높이 띠를 설정합니다. 두 값이 같으면 띠로 자르지 않습니다. */
        void setShadowReceiverHeightRange( float32 minHeight, float32 maxHeight );

        /** @brief 그림자 모양 값(원천 크기 · 접촉 그림자 길이)입니다. 방향광은 늘 갖는다. */
        const LightShadowSettings* findShadowSettings() const override { return &_shadowSettings; }
        /** @brief 그림자 모양 값을 설정합니다. */
        void setShadowSettings( const LightShadowSettings& settings );

    protected:
        /** @brief 방향(`_directionType.xyz`)을 씁니다. */
        void writeGPULightKindProperties( GPULight& outLight ) const override;

    private:
        PROPERTY( Category = "Light", DisplayName = "Ambient", Min = 0.0, Tooltip = "Ambient term" )
        float32 _ambient{ 0.28f };
        PROPERTY( Category = "Shadow", DisplayName = "Shadow Extent", Min = 0.0, Tooltip = "Half size of the shadow ortho volume", Units = m )
        float32 _shadowExtent{ 2.0f / 0.9f };
        PROPERTY( Category = "Shadow", DisplayName = "Shadow Distance", Min = 0.0, Tooltip = "Pullback toward the light: fixed volume camera distance, or how far casters beyond the fitted view are kept", Units = m )
        float32 _shadowDistance{ 2.0f };
        PROPERTY( Category = "Shadow", DisplayName = "Shadow View Distance", Min = 0.0, Tooltip = "Fit the shadow volume to the camera view up to this distance (0 = fixed volume around the origin)", Units = m )
        float32 _shadowViewDistance{ 0.0f };
        PROPERTY( Category = "Shadow", DisplayName = "Receiver Min Height", Tooltip = "Lowest world height that receives shadows when fitting to the view", Units = m )
        float32 _shadowReceiverMinHeight{ 0.0f };
        PROPERTY( Category = "Shadow", DisplayName = "Receiver Max Height", Tooltip = "Highest world height that receives shadows when fitting to the view (equal to min = no band)", Units = m )
        float32 _shadowReceiverMaxHeight{ 0.0f };
        PROPERTY( Category = "Shadow", DisplayName = "Cascade Count", Min = 1, Max = 4, Tooltip = "Cascades for a perspective camera when fitting to the view (orthographic cameras use one)" )
        uint32 _shadowCascadeCount{ 1 };
        PROPERTY( Category = "Shadow", DisplayName = "Distance Fade", Min = 0.0, Max = 1.0, Tooltip = "Fraction of the shadow view distance over which shadows fade out at its end (0 = hard cut)" )
        float32 _shadowFadeFraction{ 0.0f };
        PROPERTY( Category = "Shadow", DisplayName = "Shadow Shape", Tooltip = "Light source size for soft shadows and contact shadow length" )
        LightShadowSettings _shadowSettings{};
        PROPERTY( Category = "Shadow", DisplayName = "Cast Shadow", Tooltip = "Render this light into the shadow map" )
        uint8                  _bCastShadow   : 1;
        [[maybe_unused]] uint8 _reservedLight : 7;
    };
} // namespace sw
