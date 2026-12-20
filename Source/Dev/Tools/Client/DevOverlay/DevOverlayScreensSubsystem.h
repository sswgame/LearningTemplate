/**
 * @file DevOverlayScreensSubsystem.h
 * @brief 입력 · 포커스를 받지 않는 개발 화면(디버그 HUD · 콘솔 뷰)을 게임 화면 스택 밖에서 돌리고 사진 캡처 뒤에 칠하는 서브시스템과 그 화면의 소유 값입니다(개발 도구 `DevTools`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/UI/Screen/UIScreen.h"

namespace sw
{
    class CanvasOverlayTarget;
    class UISubsystem;

    class DevOverlayScreensSubsystem;

    /**
     * @class DevOverlayOwnedScreen
     * @brief 개발 화면 하나를 소유하는 이동 전용 값입니다. 소멸 · `reset` · 이동 대입이 그 화면을 지웁니다.
     * @details 서브시스템이 먼저 내려가면 구독이 무효가 되어 `find` 는 nullptr 이고 소멸은 아무것도 하지 않습니다(콘솔 뷰는 서브시스템보다 오래 살 수 있다).
     */
    class SW_DEV_TOOLS_API DevOverlayOwnedScreen
    {
    public:
        /** @brief 아무것도 소유하지 않습니다. */
        DevOverlayOwnedScreen() noexcept = default;

        DevOverlayOwnedScreen( const DevOverlayOwnedScreen& )            = delete;
        DevOverlayOwnedScreen& operator=( const DevOverlayOwnedScreen& ) = delete;
        DevOverlayOwnedScreen( DevOverlayOwnedScreen&& ) noexcept        = default;
        /** @brief 지금 화면을 지우고 넘겨받은 화면을 소유합니다. */
        DevOverlayOwnedScreen& operator=( DevOverlayOwnedScreen&& ) noexcept = default;

        /** @brief 소유한 화면을 지우고 비웁니다. */
        void reset() noexcept { _release.reset(); }
        /** @brief 서브시스템이 살아 있고 화면을 소유하고 있으면 true 입니다. */
        bool isHeld() const noexcept { return _release.isActive(); }
        /** @brief 소유한 화면입니다. 없으면 nullptr 입니다. */
        UIScreen* find() const;

    private:
        friend class DevOverlayScreensSubsystem;
        DevOverlayOwnedScreen( DevOverlayScreensSubsystem& owner, Subscription release, uint64 key ) noexcept;

    private:
        Subscription                _release; ///< 풀리면 서브시스템이 화면을 지운다(서브시스템이 먼저 사라지면 무효다)
        DevOverlayScreensSubsystem* _pOwner{ nullptr };
        uint64                      _key{ 0 };
    };

    /**
     * @class DevOverlayScreensSubsystem
     * @brief 개발 화면 목록입니다. 게임 UI 스택(`UISubsystem`)에 들지 않고, 화면마다 틱 · 스타일 · 레이아웃을 돌린 뒤 캔버스 겹치기 층(`CanvasOverlayLayer::DevOverlay`)에 칠합니다.
     * @details 스택 밖이라 입력 · 포커스 · 접근성 · 화면 수 · 레이어 숨김(포토 모드)이 닿지 않고, 렌더러가 사진 캡처를 읽은 뒤에 화면에 합치므로 스크린샷 · `<ExpectImage>` 골든 ·
     *          에디터 UI 캡처에 들지 않는다. 언리얼은 디버그 캔버스(`stat` · `showdebug`)를 게임 뷰포트 위 별도 단계에서 그리고, 하이레스 스크린샷은 UI 를 뺀 장면을 찍는다 — 같은 나눔이다.
     *          UI 시스템을 하나 더 세우지 않고(입력 맵 · 키 바인딩 · 모듈 언로드 구독이 겹친다) 그 틱 · 레이아웃 · 칠하기 도구만 빌려 쓴다(`UIOffscreenScreensSubsystem` 과 같은 길).
     *          게임 스레드에서만 쓴다. 기동이 UI 가 있는 범위에 더하고, 이 서브시스템을 쓰는 개발 도구(`DebugHUDSubsystem`)는 이것에 의존한다.
     */
    class SW_DEV_TOOLS_API DevOverlayScreensSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "DevOverlayScreensSubsystem" );

        explicit DevOverlayScreensSubsystem( UISubsystem& ui );
        ~DevOverlayScreensSubsystem() override;
        DevOverlayScreensSubsystem( const DevOverlayScreensSubsystem& )            = delete;
        DevOverlayScreensSubsystem& operator=( const DevOverlayScreensSubsystem& ) = delete;

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief UI 가 서는 호스트(클라이언트)에서만 선다. */
        SubsystemHostMask getSubsystemHost() const override { return EngineSubsystemHost::kClient; }

        /**
         * @brief 화면 @p screen 을 목록 맨 위에 더하고 그 소유 값을 돌려줍니다. 입력 · 포커스를 받지 않는 화면만 넘긴다(받으려면 게임 UI 스택에 올린다).
         * @details 스타일 세트는 스택에 올릴 때와 같은 길로 짓고, 문서 묶음의 스택 밖 화면으로 건다(테마가 바뀌면 다시 맞춘다). 서브시스템이 내려간 뒤에는 빈 값이다.
         */
        [[nodiscard]] DevOverlayOwnedScreen open( unique_ptr<UIScreen> screen );
        /**
         * @brief 캔버스 겹치기 등록(`SW_CANVAS_OVERLAY`)이 프레임마다 부릅니다 — 화면을 목록 순서로 @p target 의 개발 겹치기 층에 칠합니다.
         * @details 화면이 없거나 화면 그리기를 막은 동안(`UISubsystem::isOnScreenSuppressed`)에는 `acquire` 도 부르지 않는다. 목록 크기는 패킷의 뷰포트(@p target 이 안다)가 정한다.
         */
        void paint( CanvasOverlayTarget& target ) const;

    private:
        friend class DevOverlayOwnedScreen;

        /** @struct Entry @brief 화면 하나와 소유 값이 찾는 열쇠입니다. */
        struct Entry
        {
            uint64               _key{ 0 };
            unique_ptr<UIScreen> _screen{};
        };

        /** @brief UI 갱신의 그리기 뒤 칸입니다 — 화면마다 틱 · 스타일 · 레이아웃을 돌립니다(칠하기는 `paint`). */
        void update( RealSeconds unscaledDeltaTime );
        /** @brief 소유 값이 풀렸습니다. 그 화면을 문서 묶음에서 떼고 지웁니다(이미 없으면 아무것도 하지 않는다). */
        void      releaseScreen( uint64 key );
        UIScreen* findScreen( uint64 key ) const;

    private:
        UISubsystem*        _pUI;
        vector<Entry>       _listEntry;          ///< 칠하는 순서(뒤가 위)
        Subscription        _updateSubscription; ///< UI 갱신의 그리기 뒤 칸(`UISubsystem::onUpdateAfterPaint`) 구독
        IDAllocator<uint64> _keyAllocator;       ///< 코드로 지은 화면은 `UIScreen::getHandle()` 이 무효(`createScreen` 만 발급)라 열쇠를 따로 낸다. `UIOffscreenScreensSubsystem` 은 문서 화면이라 그 핸들을 쓴다
        vector<uint64>      _listTickScratch;    ///< `update` 가 틱 앞에 모으는 열쇠입니다(프레임마다 할당하지 않는다)
        SubscriptionList<>  _screenReleases;     ///< 소유 값의 구독입니다. 맨 끝 멤버라 다른 멤버보다 먼저 닫힌다
    };
} // namespace sw
