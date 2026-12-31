/**
 * @file WesternRiderViewComponent.h
 * @brief 서부극 키트의 클라이언트 몫인 기수의 화면입니다 — 카메라 초점과 HUD 글.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/MountMovementComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class PawnComponent;
    class WesternGameModeComponent;

    /**
     * @class WesternRiderViewComponent
     * @brief 서부극 키트의 클라이언트 쪽인 기수의 화면입니다. 카메라 리그 초점을 기수에 두고, 디렉터(`WesternGameModeComponent`)와 탄 말을 읽어 HUD 뷰모델(`WesternHUDViewModel`)의 탑승 상태 글 · 말 스태미나 · 무법자 글을 씁니다.
     * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_OpenWorldWestern`, 전용 서버는 짓지 않는다). 디렉터의 읽기 API(`findPlayerPawn` · `findOutlaw` · `findWesternCatalog`)만 쓰고 규칙을 고치지 않는다.
     *          디렉터와 같은 `PrePhysics` 그룹이라 카메라 디렉터(`CameraDirectorComponent`, `PostPhysics` 틱 뒤)가 이번 프레임의 초점을 읽는다.
     */
    REFLECT( Category = "Western", DisplayName = "Western Rider View",
             Tooltip = "Client side of a western game: keeps the camera rig on the rider and writes the ride and outlaw lines of the HUD from the Western Game Mode on the same object" )
    class SW_KIT_CLIENT_API WesternRiderViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit WesternRiderViewComponent( GameObject& owner );
        ~WesternRiderViewComponent() override;

        /** @brief @p director 의 무법자 글(현지화 메시지)입니다. 아무 일도 없으면(시작 명예 · 수배 없음 · 가죽 없음 · 코어 멀쩡) 비어 있어 HUD 에 아무것도 그리지 않습니다. */
        string formatOutlawStatus( const WesternGameModeComponent& director ) const;

    private:
        /** @brief 틱 뒤 게임 스레드: 판이 열렸으면 카메라 초점과 HUD 를 씁니다. */
        void updateView( GameObjectManager& manager, const WesternGameModeComponent& director );
        /** @brief 카메라 리그 초점을 기수(탔으면 기수가 붙은 말 위)의 발 아래에 둡니다. */
        void updateCameraFocus( GameObjectManager& manager, const PawnComponent& playerPawn );
        /** @brief 같은 오브젝트의 HUD 에 탑승 상태 한 줄과 말 스태미나, 무법자 글을 씁니다. */
        void updateHUD( const WesternGameModeComponent& director, const PawnComponent& playerPawn );

        /** @brief 무법자 글을 만드는 값들입니다. 같으면 글도 같아서 프레임마다 지역화 글을 다시 짜지 않습니다. */
        struct OutlawStatusKey
        {
            int32         _honor{ 0 };
            hashed_string _tier{};
            int32         _wanted{ 0 };
            int32         _bounty{ 0 };
            int32         _carcass{ 0 };
            int64         _money{ 0 };
            int32         _pelt{ 0 };
            bool          _bPresent{ false };
            bool          _bLowCore{ false };

            bool operator==( const OutlawStatusKey& other ) const
            {
                return _honor == other._honor && _tier == other._tier && _wanted == other._wanted && _bounty == other._bounty && _carcass == other._carcass && _pelt == other._pelt && _money == other._money && _bPresent == other._bPresent && _bLowCore == other._bLowCore;
            }
        };
        /** @brief 탑승 글을 만드는 값들입니다(속도는 글이 보이는 소수 한 자리). */
        struct RideStatusKey
        {
            static constexpr float32 kSpeedScale = 10.0f; ///< 글에 보이는 소수 한 자리

            hashed_string _horse{};
            MountGait     _gait{ MountGait::Idle };
            int32         _scaledSpeed{ 0 };

            bool operator==( const RideStatusKey& other ) const { return _horse == other._horse && _gait == other._gait && _scaledSpeed == other._scaledSpeed; }
        };

        /** @brief 무법자 글입니다. 값이 바뀐 프레임에만 다시 만듭니다(`formatOutlawStatus`). */
        const string& refreshOutlawStatus( const WesternGameModeComponent& director );

    private:
        PROPERTY( Category = "Scene", DisplayName = "Camera Rig", Tooltip = "Object with the CameraDirectorComponent that follows the rider" )
        GameObjectHandle _cameraRig{};
        PROPERTY( Category = "HUD", DisplayName = "Low Core Warning", Min = 0.0, Max = 100.0, Tooltip = "The HUD warns when a core falls below this" )
        float32 _lowCoreWarning{ 30.0f };

        PROPERTY( NoSave )
        uint8 _bOutlawCached : 1;
        PROPERTY( NoSave )
        uint8 _bRideCached : 1;
        PROPERTY( NoSave )
        OutlawStatusKey _outlawKey; ///< `_outlawText` 를 만든 값
        PROPERTY( NoSave )
        string _outlawText; ///< 마지막으로 만든 무법자 글(뷰모델이 새로 생겨도 이 글을 다시 쓴다)
        PROPERTY( NoSave )
        RideStatusKey _rideKey; ///< `_rideText` 를 만든 값
        PROPERTY( NoSave )
        string _rideText; ///< 마지막으로 만든 탑승 글
    };
} // namespace sw
