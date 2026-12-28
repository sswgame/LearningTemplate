/**
 * @file MaskVolumeComponent.h
 * @brief 마스크 볼륨입니다. 붙은 오브젝트를 따라 움직이는 상자 · 구 안에서 고른 효과(채널)를 끕니다(배 선체 안의 물 표면 · 물속 판정).
 * @details 언리얼 Water Body Exclusion Volume · 유니티 HDRP Water Excluder 자리이고, 채널을 둔 것은 유니티 렌더링 레이어 마스크 · Godot 가시성 레이어처럼
 *          한 장치를 여러 효과가 함께 읽게 하려는 것이다. 렌더러는 볼륨 목록을 라이트 버퍼 꼬리에 실어 픽셀이 제 월드 위치로 묻는다(binding_slots.hlsli 10 절 SW_MASK_*).
 *          스텐실 · 마스크 텍스처는 패스 하나 · 첨부 하나를 더 들고 반투명마다 순서를 맞춰야 해서, 볼륨 몇 개를 도는 쪽이 모바일 하한에서도 싸다.
 *          게임 질의(`findChannelsAt`) · 식생 · 소품 배치(`collectPlacedShapes`) · 셰이더는 같은 단위 모양 행(`PlacedVolumeShape`)을 읽는다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/VolumeShape.h"

#include "shared/binding/binding_slots.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct GPULight;

    /**
     * @brief 마스크 볼륨이 끄는 효과의 집합입니다. 값은 셰이더와 같은 정의(binding_slots.hlsli SW_MASK_CHANNEL_*)다.
     * @details 물 표면 · 물속만 읽는 쪽이 있고, 나머지는 같은 볼륨을 읽을 효과의 자리다(강수 · 식생 · 볼륨 안개 · 데칼).
     */
    ENUM( Flags )
    enum class MaskChannel : uint8
    {
        None          = 0,
        WaterSurface  = SW_MASK_CHANNEL_WATER_SURFACE,  ///< 물 표면을 그리지 않는다(water.hlsl)
        Underwater    = SW_MASK_CHANNEL_UNDERWATER,     ///< 물속이 아니다(`WaterBodyComponent::isUnderwater` — 물속 안개 · 젖음 · 발밑 표면 · 수영 구역)
        Precipitation = SW_MASK_CHANNEL_PRECIPITATION,  ///< 비 · 눈이 들지 않는다
        Placement     = SW_MASK_CHANNEL_PLACEMENT,      ///< 절차 배치(식생 `FoliageComponent` · 소품 `PropScatterComponent`)가 놓지 않는다. 언리얼 PCG 의 Difference 볼륨처럼 흩뿌리기 모두가 한 채널을 읽는다
        VolumetricFog = SW_MASK_CHANNEL_VOLUMETRIC_FOG, ///< 볼륨 안개 밀도를 넣지 않는다
        Decal         = SW_MASK_CHANNEL_DECAL,          ///< 데칼을 받지 않는다
        Water         = WaterSurface | Underwater,      ///< 선체 기본값 — 물 표면과 물속
    };

    /**
     * @class MaskVolumeComponent
     * @brief 마스크 볼륨 하나입니다(파일 머리말 참고). 모양은 컴포넌트 변환(위치 · 회전 · 배율)을 따른다 — 배 선체에 붙이면 기울어진 선체를 그대로 덮는다.
     */
    REFLECT( Category = "Environment", DisplayName = "Mask Volume", Tooltip = "Box or sphere that switches the chosen effects off inside it (water inside a hull, rain indoors)", Meta = "Icon=Cube, IconColor=Environment" )
    class SW_API MaskVolumeComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( MaskVolumeComponent );

        explicit MaskVolumeComponent( GameObject& owner )
            : SceneComponent{ owner }
        {
        }
        ~MaskVolumeComponent() override = default;

        void               setVolume( const VolumeShape& volume ) { _volume = volume; }
        const VolumeShape& getVolume() const { return _volume; }
        void               setChannels( MaskChannel channels ) { _channels = channels; }
        MaskChannel        getChannels() const { return _channels; }

        /**
         * @brief 지금 변환으로 놓인 모양입니다. 무한 모양은 0 행이라 어디서나 원점이다.
         * @return 크기가 0 인 모양(반 크기 · 반지름 0, 배율 0)이면 false 다. 아무것도 가리지 않는다
         */
        [[nodiscard]] bool tryComputePlacedShape( PlacedVolumeShape& outShape ) const;
        /** @brief 월드 점 @p worldPosition 이 모양 안(경계 포함)이면 true 입니다. */
        [[nodiscard]] bool containsPoint( const float3& worldPosition ) const;
        /** @brief 라이트 버퍼 꼬리 원소로 씁니다(배치는 binding_slots.hlsli 10 절). 모양이 비면 false 이고 @p outElement 는 그대로입니다. */
        [[nodiscard]] bool writeGPUElement( GPULight& outElement ) const;

        /** @brief @p manager 의 켜진 마스크 볼륨 가운데 @p worldPosition 을 덮는 것의 채널을 모두 합칩니다. 없으면 `None` 입니다. 게임 스레드, 읽기만 합니다. */
        [[nodiscard]] static MaskChannel findChannelsAt( const GameObjectManager& manager, const float3& worldPosition );
        /**
         * @brief @p manager 의 켜진 마스크 볼륨 가운데 채널 @p channel 을 가진 것의 놓인 모양을 @p outList 에 지우고 채웁니다(식생 · 소품 배치가 Placement 채널로 거른다).
         * @details 언리얼 Procedural Foliage Blocking Volume 처럼 짓는 때 한 번 읽는다. 게임 스레드, 읽기만 합니다.
         */
        static void collectPlacedShapes( const GameObjectManager& manager, MaskChannel channel, vector<PlacedVolumeShape>& outList );
        /**
         * @brief @p manager 의 켜진 마스크 볼륨을 GPU 원소로 @p outList 에 지우고 채웁니다(렌더 패킷 수집). 프레임 상한(SW_MAX_FRAME_MASK_VOLUME)을 넘은 볼륨은 빼고 한 번 경고합니다.
         * @details 채널이 없거나 모양이 빈 볼륨은 싣지 않는다 — 셰이더가 도는 수를 줄인다.
         */
        static void collectGPUElements( const GameObjectManager& manager, vector<GPULight>& outList );

    private:
        PROPERTY( Category = "Mask", DisplayName = "Shape", Tooltip = "Box half extents or sphere radius in the component's local space (it turns and scales with the component)" )
        VolumeShape _volume{};
        PROPERTY( Category = "Mask", DisplayName = "Channels", Tooltip = "Effects switched off inside the shape" )
        MaskChannel _channels{ MaskChannel::Water };
    };
} // namespace sw
