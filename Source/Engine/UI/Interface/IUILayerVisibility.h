/**
 * @file IUILayerVisibility.h
 * @brief 게임 창 위 UI 레이어를 숨겨 달라고 거는 창구입니다 — 포토 모드처럼 "UI 없이 보기" 를 거는 게임 코드가 UI 시스템을 모르고 겁니다.
 * @details 구현은 `UISubsystem` 이고, 없으면(전용 서버 · UI 를 넣지 않은 하네스) 칸이 비어 가릴 화면도 없다. 언리얼 `AHUD::bShowHUD` · Godot `CanvasLayer.visible` 자리입니다(기억).
 *          서브시스템 칸의 정의는 이 폴더에 있어 UI 폴더를 짓지 않는 구성에서도 칸을 읽는 쪽이 링크됩니다(`IInputCaptureQuery` · `IPlayerNotificationSink` 와 같은 모양).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/UI/Interface/UILayer.h"

namespace sw
{
    class Subscription;

    /**
     * @class IUILayerVisibility
     * @brief 레이어 숨김 요청을 받는 쪽입니다. 게임 스레드에서 부릅니다.
     */
    class SW_API IUILayerVisibility
    {
    public:
        virtual ~IUILayerVisibility() = default;

        /** @brief 레이어 집합 @p layers 를 숨기는 요청을 하나 겁니다. 요청은 레이어마다 세어 쌓이고, 돌려준 구독이 풀리면 요청도 풀립니다. 빈 집합이면 빈 구독입니다. */
        [[nodiscard]] virtual Subscription addLayerHideRequest( UILayerMask layers ) = 0;

        SW_SUBSYSTEM_SLOT( IUILayerVisibility, Optional, GameVisible );

        /** @brief 레이어 하나만 든 집합입니다(`UILayerMask` 열거자 값과 같은 식). */
        static constexpr UILayerMask toUILayerMask( UILayer layer )
        {
            return static_cast<UILayerMask>( EnumUtil::bit<uint8>( layer ) );
        }

        /** @brief @p mask 에 @p layer 가 들어 있으면 true 입니다. */
        static constexpr bool hasUILayer( UILayerMask mask, UILayer layer )
        {
            return EnumUtil::hasFlag( mask, toUILayerMask( layer ) );
        }
    };
} // namespace sw
