/**
 * @file ICameraFocusSource.h
 * @brief 카메라가 따라갈 초점을 내는 리플렉션 인터페이스입니다.
 * @details 초점을 아는 쪽은 게임마다 다른 디렉터이고 읽는 쪽은 `FollowCameraComponent` 하나라, 디렉터 기반(`GameModeComponent`)에 카메라 가상 함수를 두지 않고 디렉터가 포트로 내보낸다.
 *          언리얼 `AGameMode` 도 카메라 소비자를 기반에 두지 않는다(카메라는 `APlayerCameraManager` 가 `AActor::CalcCamera` 로 묻는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectHandle;

    /**
     * @class ICameraFocusSource
     * @brief 카메라 초점 읽기 계약입니다(`REFLECT_INTERFACE( ICameraFocusSource, _cameraFocusPort )`). 찾기는 `GameObject::findTickSafeInterface` 다.
     */
    REFLECT( Interface, Category = "Camera", DisplayName = "Camera Focus Source", Tooltip = "Contract of the component that tells the follow camera where to look" )
    struct SW_GAME_API ICameraFocusSource
    {
        REFLECT_BODY();

        /** @brief 병렬 틱 중 남이 읽어도 됩니다. 구현은 디렉터라 틱 뒤에만 씁니다(`GameModeComponent::kTickReadSafe`). */
        static constexpr bool kTickReadSafe = true;

        virtual ~ICameraFocusSource() = default;

        /**
         * @brief 카메라가 따라갈 초점을 답합니다. @p outFocusObject 는 따라갈 오브젝트(비면 자리만), @p outFocusPosition 은 구현이 아는 자리(오브젝트가 없을 때 쓴다)입니다.
         * @return 초점이 없으면 false 입니다.
         */
        [[nodiscard]] virtual bool readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const = 0;
    };

    struct CameraFocusPortAccessTag;

    /** @brief `CameraFocusPort` 가 주인의 private 포트 멤버 · `readCameraFocus` 에 닿는 통로입니다(`REFLECT_BODY()` 가 `ReflectAccess` 를 친구로 연다). */
    template <>
    struct ReflectAccess<CameraFocusPortAccessTag>
    {
        template <typename TOwner>
        static bool readOwnerFocus( const ICameraFocusSource& port, GameObjectHandle& outFocusObject, float3& outFocusPosition )
        {
            return getPortOwner<const TOwner>( port, offsetof( TOwner, _cameraFocusPort ) ).readCameraFocus( outFocusObject, outFocusPosition );
        }
    };

    /**
     * @brief 주인 @p TOwner 의 `readCameraFocus` 로 카메라 초점 계약을 넘기는 포트입니다. 주인은 `REFLECT_INTERFACE( ICameraFocusSource, _cameraFocusPort )` 와
     *        `CameraFocusPort<TOwner> _cameraFocusPort;` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다).
     */
    template <typename TOwner>
    struct CameraFocusPort final : ICameraFocusSource
    {
        [[nodiscard]] bool readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const override
        {
            return ReflectAccess<CameraFocusPortAccessTag>::readOwnerFocus<TOwner>( *this, outFocusObject, outFocusPosition );
        }
    };
} // namespace sw
