/**
 * @file UIScreenStack.h
 * @brief UI 화면 스택(`UIScreenStack`)입니다. 올린 화면을 소유하고 그 수명(올리기 · 지연 닫기 · 모듈 내림), 활성 화면, 게임 정지 요청, 레이어 숨김 요청을 맡습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Interface/IUILayerVisibility.h"
#include "Engine/UI/Screen/UIScreenDef.h"

namespace sw
{
    struct TypeInfo;

    class UIScreen;
    class UISubsystem;

    /**
     * @class UIScreenStack
     * @brief 올린 화면을 소유합니다. 그리기 순서는 레이어 순서, 같은 레이어 안에서는 쌓인 순서이고 입력은 그 역순입니다.
     * @details 언리얼 CommonUI 의 `UCommonActivatableWidgetContainerBase` 가 레이어마다 위젯을 쌓고 활성 위젯 · 닫기 전환을 정하는 자리다.
     *          활성 화면: 맨 위에서 포커스를 받는 화면이며 포커스와 UI 액션을 받는다. 입력을 막는 화면(모달 · 로딩)을 지나 내려가지 않는다. 덮인 화면은 그때의 포커스를 기억했다가 다시 활성이 되면 돌려준다.
     *          닫기: 지연 처리한다 — 표시만 하고, `UISubsystem` 이 입력 처리와 갱신의 정해진 자리에서 `applyPendingCloses` 로 지운다. `Close` 애니메이션이 있으면 끝난 뒤에 지운다.
     *          정지: 정지 화면(`UIScreenDef::_bPausesGame`)이 하나라도 있는 동안 게임 시간 정지 요청 하나를 든다. 닫는 중인 화면은 세지 않는다 — 요청은 화면을 지우며 활성 화면을 다시 정할 때 풀린다.
     *          핫 리로드: 내려가는 모듈의 타입이 든 화면은 그 자리에서 닫고, 문서로 연 기본 화면은 다음 갱신이 다시 연다.
     *          `UISubsystem` 이 소유하고 상수로만 내준다(`getScreenStack`). 밖에서 화면을 닫는 길은 화면을 소유한 값(`UIOwnedScreen`)과 화면 자신(`UIScreen::close`) 둘이다.
     *          그리기 태스크가 화면 목록과 트리를 읽으므로, 프레임 단계 밖에서 불릴 수 있는 고치는 함수(`push` · `closeScreen` · 화면 지우기)는 스스로 그리기를 기다린다.
     */
    class SW_API UIScreenStack final : public IUILayerVisibility
    {
    public:
        explicit UIScreenStack( UISubsystem& ui );
        ~UIScreenStack() override;
        UIScreenStack( const UIScreenStack& )            = delete;
        UIScreenStack& operator=( const UIScreenStack& ) = delete;

        // --- 찾기 ---------------------------------------------------------------
        /** @brief 이 스택을 가진 UI 시스템입니다. */
        UISubsystem& getUISubsystem() const { return _ui; }
        /** @brief 그리기 순서(레이어, 쌓인 순서)의 화면 목록입니다. 입력은 역순입니다. */
        const vector<unique_ptr<UIScreen>>& getScreens() const { return _listScreen; }
        /** @brief 화면을 찾습니다. 없거나 이미 지웠으면 nullptr 입니다(닫는 중인 화면은 찾을 수 있습니다). */
        UIScreen* findScreen( UIScreenHandle handle ) const;
        /** @brief 닫는 중이 아닌 화면을 찾습니다. 없거나 닫는 중이면 nullptr 입니다(콜백이 들고 있던 핸들로 화면에 돌아올 때). */
        UIScreen* findOpenScreen( UIScreenHandle handle ) const;
        /** @brief `findOpenScreen` 을 @p TScreen 으로 받은 것입니다. @p handle 은 @p TScreen 으로 연 화면이어야 한다. */
        template <typename TScreen>
        TScreen* findOpenScreen( UIScreenHandle handle ) const
        {
            return static_cast<TScreen*>( findOpenScreen( handle ) );
        }
        /** @brief 맨 위부터 내려가며 닫는 중이 아닌 첫 @p TScreen(파생 포함) 화면입니다. 없으면 nullptr 입니다. 감시 값이 "열린 그 화면" 을 찾는다. */
        template <typename TScreen>
        const TScreen* findTopOpenScreen() const
        {
            return static_cast<const TScreen*>( findTopOpenScreen( *TScreen::StaticType() ) ); // 찾기가 형식(파생 포함)으로 걸렀다
        }
        /** @brief 지금 활성 화면(맨 위에서 포커스를 받는 화면)을 반환합니다. 입력을 막는 화면 아래로는 내려가지 않습니다. 없으면 nullptr 입니다. */
        UIScreen* getActiveScreen() const { return findScreen( _activeScreen ); }
        /**
         * @brief 메뉴 스택 깊이: 닫히는 중이 아니고 포커스를 받을 수 있는 화면(`UIScreen::canTakeFocus`, HUD · Overlay 제외) 수입니다. 시나리오 감시 값(`UI.MenuStackDepth`)이 쓴다.
         * @details HUD · 알림 · 로딩 뒤 검은 페이드(Overlay)와 닫기 애니메이션 중인 화면을 세면 값이 게임 · 프레임 타이밍에 달린다(일시정지 → 옵션이 2 가 아니라 3 이었다).
         */
        uint32 getMenuStackDepth() const;
        /** @brief Loading 레이어 화면(로딩 화면)이 떠 있으면 true 입니다(닫는 중인 화면은 제외). 자동화의 "씬 플레이 중" 판정은 이 값이 false 가 된 뒤에 합니다. */
        bool isLoadingScreenShown() const;
        /** @brief 모달이나 로딩 화면이 떠 있어 게임 입력을 막아야 하면 true 입니다(플레이어 컨트롤러가 의도를 0 으로 둡니다). */
        bool isGameInputBlocked() const;
        /** @brief 활성 화면이 OS 커서를 필요로 하면 true 입니다(플레이어 컨트롤러가 마우스 잠금을 쉽니다). */
        bool needsCursor() const;
        /**
         * @brief 입력을 받을 수 있는 화면 범위의 아래 끝 색인입니다. 위에서부터 보아 처음 만나는 입력 차단 화면(`receivesInput` 이고 `shouldBlockLowerInput`)의 색인, 없으면 0 이다.
         * @details 포인터 대상 찾기(`UIInputRouter`)와 접근성 화면 모으기(`UIAccessibilitySubsystem`)가 이 색인 위에서 `UIScreen::receivesInput` 인 화면만 본다.
         */
        static uint32 getInputBarrierIndex( const vector<unique_ptr<UIScreen>>& listScreen );

        // --- 레이어 숨김 ---------------------------------------------------------------
        /**
         * @brief 레이어 집합 @p layers 의 화면을 숨기는 요청을 하나 겁니다(포토 모드의 "UI 없이 보기" 같은 곳). 요청은 레이어마다 세어 쌓이므로 둘이 같은 레이어를 숨겨도 하나를 풀 때 다시 보이지 않습니다.
         * @details 돌려준 구독이 요청의 주인입니다(`GameTimeScaleSubsystem::addPauseRequest` 와 같은 모양 — 건 쪽이 사라지면 풀린다). 숨긴 레이어의 화면은 그리지 않고 포인터를 받지 않으며(`UIScreen::isHiddenByLayer`), 화면 상태 · 포커스 · 틱 · 애니메이션은 그대로이고
         *          요청 뒤에 열린 화면도 숨깁니다. 엔진은 레이어 가시성 기능만 주고 어느 레이어를 숨길지는 거는 쪽의 데이터가 정합니다(Godot `CanvasLayer.visible`, 언리얼 `AHUD::bShowHUD`, 유니티 `Canvas.enabled`).
         *          띄운 그리기는 띄울 때의 숨긴 레이어를 값으로 들고 돌아서, 요청은 그리기를 기다리지 않는다.
         */
        [[nodiscard]] Subscription addLayerHideRequest( UILayerMask layers ) override;
        /** @brief 숨김 요청이 하나라도 걸린 레이어입니다. */
        UILayerMask getHiddenLayers() const { return _hiddenLayers; }

        // --- UI 시스템 · 화면 소유자가 부르는 것 -------------------------------------------------
        /** @brief 새 화면 핸들입니다. 스택 밖 화면(`UIScreenDocuments::registerExternalScreen`)도 같은 번호 줄을 쓴다. 번호는 다시 쓰지 않는다. */
        UIScreenHandle allocateHandle() { return UIScreenHandle{ _handleAllocator.allocate() }; }
        /** @brief 화면 @p screen 을 그 레이어의 맨 위에 올리고 `Open` 애니메이션을 튼 뒤 활성 화면을 다시 정합니다. 스타일은 부르는 쪽(`UISubsystem::pushScreen`)이 먼저 맞춘다. */
        UIScreenHandle push( unique_ptr<UIScreen> screen );
        /**
         * @brief 화면을 닫습니다. 지연 처리하므로 이벤트 처리 중에 닫아도 이번 경로가 끝난 뒤(`applyPendingCloses`)에 지웁니다.
         * @details 화면에 `Close` 애니메이션이 있으면 재생하고 끝난 뒤 지운다. 그동안 화면은 입력과 포커스를 받지 않고 그리기만 한다.
         */
        void closeScreen( UIScreenHandle handle );
        /** @brief 화면 @p handle 을 소유하는 구독입니다 — 풀리면 닫습니다(`UIOwnedScreen`). */
        [[nodiscard]] Subscription ownScreen( UIScreenHandle handle );
        /** @brief 닫기를 요청한 화면을 지우고 활성 화면을 다시 정합니다. 닫기 애니메이션이 도는 화면은 남깁니다. */
        void applyPendingCloses();
        /** @brief 닫는 중이 아닌 화면마다 `UIScreen::onTick` 을 부릅니다(틱이 화면을 올리고 닫아도 되도록 번호로 돕니다). */
        void updateScreens( float32 deltaSeconds );
        /** @brief 모듈 다시 로드로 닫은 문서 화면을 다시 엽니다. */
        void reopenClosedScreens();
        /**
         * @brief 클래스(`UIScreen::getTypeInfo`)나 위젯(`Widget::getTypeInfo`)이 @p moduleName 의 타입인 화면을 그 자리에서 닫습니다(모듈을 내리기 전의 알림 `ModulePhase::Unloading`).
         * @details 문서로 연 기본 화면은 다음 `reopenClosedScreens` 가 다시 연다(새 이미지의 위젯 타입으로).
         *          뷰모델은 게임이 소유해 게임과 함께 사라지고, 사라질 때 바인딩이 놓는다 — 여기서 볼 것이 없다.
         */
        void closeScreensOfModule( string_view moduleName );
        /** @brief 게임 인스턴스가 끝났습니다. 게임이 연 화면(겹치기 · 로딩 층 밖)과 이미 닫히는 화면을 애니메이션 없이 닫기로 표시하고 정지 요청을 풉니다. */
        void closeGameScreens();
        /** @brief 화면을 모두 그 자리에서 지우고 정지 요청을 풉니다(종료). */
        void clear();

    private:
        const UIScreen* findTopOpenScreen( const TypeInfo& type ) const;
        /** @brief 화면 @p index 를 바로 지웁니다(포인터와 포커스가 그 트리를 놓게 합니다). */
        void destroyScreenAt( uint32 index );
        /** @brief 활성 화면과 게임 정지를 다시 정합니다(화면을 올리고 지운 뒤 부릅니다). */
        void refreshActiveScreen();
        /** @brief 정지 화면이 하나라도 있으면 게임 시간 정지 요청을 걸어 두고, 없으면 풉니다. */
        void syncPauseRequest();
        /** @brief 화면의 소유 구독이 풀렸습니다(@p handle 은 `UIScreenHandle`). */
        void releaseOwnedScreen( uint64 handle );
        /** @brief 레이어 숨김 요청 하나의 구독이 풀렸습니다(@p layers 는 `UILayerMask`). */
        void releaseLayerHideRequest( uint64 layers );
        /** @brief 레이어마다의 숨김 요청 수에서 `_hiddenLayers` 를 다시 만듭니다. */
        void rebuildHiddenLayers();

    private:
        UISubsystem&                 _ui;                 ///< 소유자(입력 라우터 · 그리기 대기 · 문서로 다시 열기)
        vector<unique_ptr<UIScreen>> _listScreen;         ///< 그리기 순서(레이어, 쌓인 순서)로 정렬한 목록
        vector<UIScreenHandle>       _listTickScratch;    ///< `updateScreens` 가 도는 번호입니다(프레임마다 다시 씁니다).
        vector<string>               _listReopenDocument; ///< 모듈 다시 로드로 닫은 문서 화면입니다(다음 갱신이 다시 엽니다).
        IDAllocator<uint32>          _handleAllocator;    ///< 화면 핸들 번호
        UIScreenHandle               _activeScreen;       ///< 활성 화면(`refreshActiveScreen` 이 정한다)
        array<uint16, kUILayerCount> _arrLayerHideCount;  ///< 레이어마다 건 숨김 요청 수입니다.
        UILayerMask                  _hiddenLayers;       ///< 숨김 요청이 하나라도 걸린 레이어입니다(`_arrLayerHideCount` 에서 만든 값).
        uint8                        _bPendingClose;      ///< 닫기를 요청한 화면이 있는지 나타냅니다.
        Subscription                 _pauseRequest;       ///< 정지 화면이 하나라도 있는 동안 건 게임 시간 정지 요청입니다(`syncPauseRequest`).
        Subscription::Target<uint64> _screenCloseTarget;  ///< 소유한 쪽이 닫을 화면의 구독입니다(`ownScreen`).
        Subscription::Target<uint64> _layerHideTarget;    ///< 레이어 숨김 요청의 구독입니다(`addLayerHideRequest`).
    };
} // namespace sw
