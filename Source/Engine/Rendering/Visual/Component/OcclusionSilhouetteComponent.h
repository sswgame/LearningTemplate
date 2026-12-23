/**
 * @file OcclusionSilhouetteComponent.h
 * @brief 벽 · 기둥에 가려진 캐릭터의 가린 부분만 단색 또는 외곽선으로 비치게 하는 컴포넌트입니다(언리얼 Render CustomDepth + 실루엣 후처리, 유니티 URP Render Objects 의 ZTest Greater).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 가려진 부분을 비치는 모양입니다. */
    ENUM()
    enum class OcclusionSilhouetteMode : uint8
    {
        Fill,    ///< 가려진 부분을 단색으로 덮는다(불투명도는 색의 a)
        Outline, ///< 가려진 부분의 테두리만 그린다
    };

    /**
     * @class OcclusionSilhouetteComponent
     * @brief 같은 오브젝트의 메시 컴포넌트에 실루엣 강조(`InstanceHighlightStyle::OccludedFill` · `OccludedOutline`)를 겁니다. 그리기는 렌더러의 실루엣 두 패스가 한다.
     * @details 언리얼은 프리미티브마다 `bRenderCustomDepth` 를 켜지만 캐릭터는 메시가 여럿이라 오브젝트에 하나 둔다. 플레이 시작과 칸을 바꿀 때 한 번 걸고 틱하지 않는다
     *          (표시 대상이 많아도 비용이 늘지 않는다). 플레이 뒤에 붙은 메시는 자기 시작에서 이 값을 받는다(`MeshComponent::onBeginPlay`).
     *          메시의 실루엣 칸(`MeshComponent::setSilhouette`)은 상호작용 강조(`InteractableComponent`)와 따로라, 강조가 켜진 동안은 그쪽이 보이고 끄면 실루엣이 돌아온다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Occlusion Silhouette", Tooltip = "Shows the hidden part of this object's meshes through walls as a solid color or an outline" )
    class SW_API OcclusionSilhouetteComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit OcclusionSilhouetteComponent( GameObject& owner );
        ~OcclusionSilhouetteComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 인스펙터 · 데이터 편집도 설정자처럼 메시에 바로 건다. */
        void onPropertyChanged( hashed_string propertyName ) override;

        void                    setEnabled( bool bEnabled );
        bool                    isEnabled() const { return _bEnabled != 0; }
        void                    setMode( OcclusionSilhouetteMode mode );
        OcclusionSilhouetteMode getMode() const { return _mode; }
        /** @brief 색을 정합니다. rgb 는 sRGB 로 적은 색이고 a 는 불투명도입니다. */
        void          setColor( const float4& color );
        const float4& getColor() const { return _color; }

        /** @brief 메시에 걸 강조입니다. 꺼져 있으면 강조 없음이고, 색은 sRGB 를 풀어 선형으로 담는다. */
        [[nodiscard]] InstanceHighlight makeHighlight() const;
        /** @brief 같은 오브젝트의 메시 컴포넌트마다 `makeHighlight` 를 겁니다. */
        void applyToMeshes();

    private:
        PROPERTY( Meta = "Color", Tooltip = "Silhouette color (rgb, sRGB) and opacity (a)" )
        float4 _color{ 0.25f, 0.6f, 1.0f, 0.6f };
        PROPERTY( Tooltip = "Fill covers the hidden part; Outline draws only its edge" )
        OcclusionSilhouetteMode _mode{ OcclusionSilhouetteMode::Fill };
        PROPERTY( Tooltip = "Show the hidden part of the meshes through walls" )
        uint8                  _bEnabled : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
