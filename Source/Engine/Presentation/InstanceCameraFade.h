/**
 * @file Engine/Presentation/InstanceCameraFade.h
 * @brief 카메라와 대상 사이를 가린 메시를 디더로 흐리는 값입니다. 게임 코드(카메라 디렉터)가 GPU 인스턴스 칸의 담는 법을 모르고 정합니다.
 * @details 담는 일은 렌더러의 인스턴스 수집(`GPUSceneBuilder` → `GPUInstance::_cameraFade`)이 하고, 셰이더는 등장 디더와 같은 문턱으로 픽셀을 버린다
 *          (binding.hlsli 8-1 절). 불투명 패스에서 버리므로 투명 정렬 문제가 없다(언리얼 DitherTemporalAA 로 하는 카메라 가림 페이드와 같은 자리).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 카메라 가림 처리 방식입니다. 카메라 프리셋 `<Occlusion mode>` 이 이름으로 적는다.
     * @details Cinemachine Deoccluder 는 가린 것을 피해 카메라를 옮기고, 언리얼 게임들은 가린 것을 흐린다. 이 열거는 흐리는 쪽이다(옮기는 쪽은 스프링 암 `<Collision>`).
     */
    ENUM()
    enum class CameraOcclusionMode : uint8
    {
        None = 0, ///< 처리하지 않는다
        Fade,     ///< 가린 메시 전체를 디더로 흐린다
        Hole,     ///< 화면에서 대상 둘레 원 안의 가린 메시만 디더로 지운다(뷰의 원은 `CameraComponent::setOcclusionHole`)
    };

    /** @struct InstanceCameraFade @brief 메시 하나의 카메라 가림 값입니다. 방식이 None 이거나 불투명도가 1 이면 처리하지 않습니다. */
    struct InstanceCameraFade
    {
        CameraOcclusionMode _mode{ CameraOcclusionMode::None };
        float32             _opacity{ 1.0f }; ///< 남기는 픽셀 비율(0 ~ 1). Hole 이면 원 가운데의 값이다

        /** @brief 화면에 무엇이든 바꾸면 true 입니다. */
        bool isActive() const { return _mode != CameraOcclusionMode::None && _opacity < 1.0f; }
        bool operator==( const InstanceCameraFade& other ) const { return _mode == other._mode && _opacity == other._opacity; }
        bool operator!=( const InstanceCameraFade& other ) const { return ( *this == other ) == false; }
    };
} // namespace sw
