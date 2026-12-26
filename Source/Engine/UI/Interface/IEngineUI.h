/**
 * @file IEngineUI.h
 * @brief 엔진 루프 · 게임 호스트 루프가 런타임 UI 를 돌리는 창구입니다 — 엔진 루프는 UI 헤더를 읽지 않고 이 창구만 부릅니다(`IEngineRenderer` 와 같은 모양).
 * @details 구현은 `UISubsystem` 이고 기동 범위와 엔진 서브시스템 칸에 이 타입으로 건다. 전용 서버는 UI 폴더를 짓지 않아 창구가 없고 엔진은 그 단계를 건너뛴다.
 *          언리얼 `FSlateApplication` 의 틱을 엔진 루프가 묻지 않고 호스트가 붙이는 것과 같은 자리다(기억).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    struct ScopedMemoryTag;

    /** @struct EngineUIFrame @brief UI 한 프레임의 입력입니다(엔진 루프가 주 출력에서 채운다). */
    struct EngineUIFrame
    {
        uint32      _width{ 0 };            ///< 게임이 그려지는 픽셀 너비(주 출력 · 없으면 백버퍼)
        uint32      _height{ 0 };           ///< 픽셀 높이
        int2        _pointerOrigin{ 0, 0 }; ///< 주 출력의 창 안 왼쪽 위(백버퍼면 0)
        float32     _contentScale{ 1.0f };  ///< 주 창의 DPI 배율
        float4      _safeInsets{};          ///< 플랫폼 안전 여백(왼 · 위 · 오른 · 아래 픽셀 — 창 전체에 그릴 때만, 아니면 0)
        RealSeconds _unscaledDeltaTime{};   ///< 실제 경과 — 정지 메뉴 아래서도 애니메이션 · 알림이 흐른다
        bool        _bGamePaused{ false };  ///< 게임 시간이 섰다(`Engine::update`) — 자막은 소리와 같이 선다
    };

    /** @class IEngineUI @brief 런타임 UI 의 프레임 단계입니다. 게임 스레드에서 부릅니다. */
    class SW_API IEngineUI
    {
    public:
        virtual ~IEngineUI() = default;

        /** @brief 게임 틱보다 먼저 입력을 받습니다 — UI 가 먹은 행동은 이번 프레임 폰의 의도에 들지 않는다. 서지 않았으면 아무 일도 하지 않습니다. */
        virtual void processFrameInput( RealSeconds unscaledDeltaTime ) = 0;
        /** @brief 씬 틱 뒤 UI 를 갱신합니다(음성 자막 신호 · 화면 틱 · 레이아웃). 그리기는 태스크로 띄우고 돌아옵니다(`completeFrame` 이 합류). 서지 않았으면 아무 일도 하지 않습니다. */
        virtual void updateFrame( const EngineUIFrame& frame ) = 0;
        /** @brief `updateFrame` 이 띄운 그리기에 합류합니다. 캔버스를 읽기 전과 프레임 끝에 부릅니다. 띄운 것이 없으면 아무 일도 하지 않습니다. */
        virtual void completeFrame( const ScopedMemoryTag& memoryScope ) = 0;
        /** @brief 게임 update 가 돌지 않는 동안(에디터 멈춤 · Simulate) 화면 그리기와 포인터 입력을 막습니다. */
        virtual void setOnScreenSuppressed( bool bSuppressed ) = 0;

        SW_SUBSYSTEM_SLOT( IEngineUI, Optional, GameVisible );
    };
} // namespace sw
