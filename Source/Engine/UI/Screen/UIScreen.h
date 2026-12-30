/**
 * @file UIScreen.h
 * @brief 화면 하나를 정의합니다. 위젯 트리 하나와 그 성질(레이어, 모달, 포커스, 커서, 게임 정지)을 가지며, `UIScreenStack` 이 레이어마다 쌓습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/UI/Animation/UIAnimationPlayer.h"
#include "Engine/UI/Document/UIBindingDef.h"
#include "Engine/UI/Interface/UILayer.h"
#include "Engine/UI/Screen/UIScreenDef.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct UIScreenContent;
    struct UIStyleSheetAsset;

    class Subscription;
    class UIBindingManager;
    class UIScreenStack;
    class UIStyleResolver;
    class UISubsystem;
    class ListViewWidget;
    class UIViewModel;
    class Widget;

    /**
     * @class UIScreen
     * @brief 활성화할 수 있는 화면 하나입니다(언리얼 CommonUI 의 `UCommonActivatableWidget`). 위젯 트리 하나를 소유합니다.
     * @details 맨 위에서 포커스를 받는 화면이 입력을 받는다(`UIScreenStack` 의 "활성 화면"). 다른 화면이 덮으면 그때의 포커스 위젯을 기억했다가
     *          다시 활성이 되면 돌려준다. 닫기(`close`)는 지연 처리하므로, 이벤트 처리 중에 닫아도 이번 경로가 끝난 뒤에 지워진다.
     *
     *          명령: 트리의 위젯이 낸 명령(버튼의 `_command`, 클릭, `UI.Accept`)은 `onCommand` 로 온다. 기본 구현은 `registerCommand` 로 등록한 함수를
     *          부르고, C++ 화면 클래스는 명령마다 그 이름의 반사 함수 하나(`FUNCTION() void 이름()`)를 둔다(`runCommand`).
     *          문서로 연 화면(`UISubsystem::openScreen`)은 그 문서 경로와 문서에서 분리한 바인딩 식을 보관한다.
     *
     *          애니메이션: 화면마다 재생기 하나(`getAnimationPlayer`)가 문서의 `<_listAnimation>` 을 가진다. `Open` 은 올릴 때, `Close` 는 닫을 때
     *          재생하고, 닫기는 `Close` 가 끝난 뒤에 실제로 지운다(그동안 화면은 입력과 포커스를 받지 않는다).
     *
     *          타입: 엔진 밖(키트 · 게임) 모듈의 화면 클래스는 `REFLECT( Abstract )` 를 붙이고 `REFLECT_BODY( Override );` 로 `getTypeInfo()` 를 재정의한다(위젯 · 뷰모델과 같은 규칙).
     *          그 모듈을 내릴 때 UI 가 타입의 모듈 이름으로 그 화면을 닫는다(`ModulePhase::Unloading`). 엔진 화면 클래스는 재정의하지 않아도 된다(엔진은 내려가지 않는다).
     */
    REFLECT( Abstract )
    class SW_API UIScreen
    {
    public:
        REFLECT_BODY();

        UIScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        virtual ~UIScreen();

        /** @brief 동적 리플렉션 타입입니다. 엔진 밖 모듈의 화면 클래스는 자기 `StaticType()` 을 반환하도록 재정의합니다. */
        virtual const TypeInfo* getTypeInfo() const;
        UIScreen( const UIScreen& )            = delete;
        UIScreen& operator=( const UIScreen& ) = delete;

        WidgetTree&        getTree() { return _tree; }
        const WidgetTree&  getTree() const { return _tree; }
        const UIScreenDef& getDesc() const { return _desc; }
        UIScreenHandle     getHandle() const { return _handle; }
        /** @brief 이 화면을 올린 UI 시스템입니다. 올리기 전이거나 스택 밖 화면이면 nullptr 입니다. */
        UISubsystem* getUISubsystem() const;
        /** @brief 포커스와 UI 액션을 받는 화면이면 true 입니다. 성질이 그렇고 HUD 나 오버레이 레이어가 아니어야 합니다. */
        bool canTakeFocus() const;
        /** @brief 포인터 이벤트를 받는 화면이면 true 입니다. 오버레이 레이어(알림)와 레이어 가시성 요청으로 숨긴 화면은 받지 않습니다. */
        bool receivesPointer() const { return _desc._layer != UILayer::Overlay && isHiddenByLayer() == false; }
        /** @brief 이번 입력 처리에서 포인터 · 접근성 입력을 받을 후보면 true 입니다(닫는 중이 아니고 포인터를 받는 화면). */
        bool receivesInput() const { return isClosing() == false && receivesPointer(); }
        /** @brief 레이어 숨김 요청(`UIScreenStack::addLayerHideRequest`)이 이 화면의 레이어를 숨기고 있으면 true 입니다. 숨긴 화면은 그리지 않고 포인터를 받지 않습니다(상태·포커스는 그대로). 스택 밖 화면은 숨지 않습니다. */
        bool isHiddenByLayer() const;
        /** @brief 아래 화면과 게임의 입력을 막는 화면이면 true 입니다. 모달이거나 로딩 레이어입니다. */
        bool shouldBlockLowerInput() const { return _desc._bModal || _desc._layer == UILayer::Loading; }
        /** @brief 닫기를 요청했는지 나타냅니다(이번 입력 처리가 끝나면 지워집니다). */
        bool isClosing() const { return _bClosing == SW_TRUE; }
        /** @brief 이 화면을 닫습니다(지연, `UIScreenStack::closeScreen`). 문서의 명령 `Close` 가 이 함수입니다(`runCommand`). */
        FUNCTION( Category = "Screen Command", Tooltip = "Close this screen" )
        void close();
        /** @brief 이 화면을 생성한 문서 경로입니다(코드로 만든 화면이면 빈 문자열). */
        const string& getDocumentPath() const { return _documentPath; }
        /** @brief 문서에서 분리한 바인딩 식입니다(위젯 번호가 채워진 것이며, 바인딩 단계가 연결합니다). */
        const vector<UIBindingDef>& getBindings() const { return _listBinding; }
        /** @brief 문서 · 조각 · 스타일 시트를 찾을 변형의 태그입니다(엔진 태그에서 바꿔 끼울 축 — `UIScreenDocuments::setAssetTagOverride`). 게임 화면은 빈 집합(엔진 판)입니다. */
        const AssetTagSet& getAssetTagOverride() const { return _assetTagOverride; }
        /** @brief 이 화면의 스타일 세트(테마, 문서 시트 순서)입니다. 올리기 전이면 nullptr 입니다. */
        UIStyleResolver* findStyleResolver() const { return _styleResolver.get(); }
        /** @brief 다른 화면에 덮일 때 포커스를 가졌던 위젯입니다(다시 활성이 되면 `UIInputRouter::restoreFocus` 가 돌려준다). 없으면 `kInvalidWidgetID` 입니다. */
        WidgetID getLastFocusedWidget() const { return _lastFocused; }
        /**
         * @brief 뷰모델을 연결합니다(nullptr 이면 해제). 다음 바인딩 단계가 식을 다시 연결하고 모든 필드를 씁니다.
         * @details 소유는 게임이 한다. 화면보다 먼저 지우면 바인딩이 그 뷰모델을 놓는다(위젯 값은 마지막 값으로 남는다).
         */
        void              setViewModel( UIViewModel* pViewModel );
        UIBindingManager& getBindingManager() { return *_bindingManager; }
        /** @brief 트리의 위젯 @p widget 의 필드 @p propertyName 을 사용자 입력이 바꿨을 때 부릅니다(`Widget::notifyValueEdited`). 양방향 바인딩이 소스에 값을 되씁니다. */
        void onWidgetValueEdited( Widget& widget, const hashed_string& propertyName );
        /** @brief 이 화면의 애니메이션과 트윈 재생기입니다(`UISubsystem::update` 의 애니메이션 단계가 진행합니다). */
        UIAnimationPlayer&       getAnimationPlayer() { return _animationPlayer; }
        const UIAnimationPlayer& getAnimationPlayer() const { return _animationPlayer; }

        /**
         * @brief 명령 @p command 를 받을 함수를 등록하고 그 구독을 돌려줍니다. 구독이 사라지면 해제합니다. 같은 명령에 다시 등록하면 교체합니다.
         * @details 전역 명령 표(`UIGlobalCommandRegistrySubsystem`)와 같은 `RegistrationList::addOverride` 다 — 교체된 옛 구독을 놓으면 그 그림자만 버리고,
         *          새 구독이 먼저 풀리면 아직 쥔 옛 등록이 돌아온다. 화면이 먼저 닫히면 구독은 무효가 됩니다.
         */
        [[nodiscard]] Subscription registerCommand( const hashed_string& command, const UICommandDelegate& handler );

        /**
         * @brief 트리의 위젯 @p source 가 명령 @p command 를 냈을 때 불립니다. 처리했으면 true 입니다.
         * @details 기본 구현은 `registerCommand` 로 등록한 함수를 부르고, 없으면 이 화면 형식의 명령 함수를 부른다(`runCommand`). 명령 함수가 거절하면(`refuseCommand`) false 다.
         *          아무도 처리하지 않으면 경고를 한 줄 남겨, 문서의 명령 이름 오타가 조용히 묻히지 않게 한다.
         */
        virtual bool onCommand( const hashed_string& command, Widget& source );
        /**
         * @brief 형식 @p type 의 화면 명령 함수 @p command 를 @p pTarget 에 부릅니다. 그런 함수가 없으면 false 입니다.
         * @details 화면 명령 하나는 반사 함수 하나(`FUNCTION() void 이름()`)이고 문서의 `_command` 글이 그 함수 이름이다(대소문자 무시). 명령을 더하면 그 함수 하나를 더한다 —
         *          명령 열거 · `switch` · 등록 줄을 두지 않는다(언리얼 UMG 가 단추 이벤트를 `UFUNCTION` 이름으로 묶는 자리). 값을 돌려주거나 인자를 받는 반사 함수와
         *          생성자는 꼴이 달라 부르지 않는다. 화면 밖에서 명령을 받는 쪽(`ReplayBar`)도 제 형식으로 이 함수를 쓴다. @p pTarget 은 @p type 의 객체 주소다.
         */
        [[nodiscard]] static bool runCommand( const TypeInfo& type, void* pTarget, const hashed_string& command );
        /** @brief 트리의 위젯 @p source 가 명령(버튼 클릭)을 냅니다. `onCommand` 로 보내고, 처리하지 않으면 UI 시스템의 전역 명령 표(`UIGlobalCommandRegistrySubsystem`)로 보내며, 거기서도 없으면 경고합니다(스택 밖 화면 — 에디터 미리보기 · 개발 화면 — 은 명령을 받을 게임 코드가 없어 Info). 빈 명령은 무시합니다. */
        void dispatchCommand( const hashed_string& command, Widget& source );

        /**
         * @brief `UI.Back` 을 아무 위젯도 처리하지 않았을 때 불립니다. 처리했으면 true 입니다.
         * @details 기본 구현은 스스로 닫는다. 확인 창은 "취소" 로, 첫 화면(타이틀)은 아무것도 하지 않도록 재정의한다.
         */
        virtual bool onBack();
        /**
         * @brief 화면 단위 액션 @p action(`UI.TabNext`, `UI.TabPrevious`, `UI.ContextMenu`)을 포커스 경로의 위젯이 처리하지 않았을 때 불립니다. 처리했으면 true 입니다.
         * @details 탭 줄 옮기기처럼 포커스와 무관한 화면의 액션이다(CommonUI 화면이 묶는 액션). 기본 구현은 처리하지 않는다.
         */
        virtual bool onUnhandledAction( const hashed_string& action );
        /** @brief `UISubsystem::update` 마다 바인딩 앞에서 불립니다. 시간에 따라 바꿔야 하는 것(카운트다운, 키 받기)을 처리하는 곳입니다. 기본은 아무것도 하지 않습니다. */
        virtual void onTick( float32 deltaSeconds );
        /** @brief 이 화면이 활성인 동안 UI 액션(탐색, 확인, 뒤로)을 받는지 나타냅니다. 원시 입력을 받는 화면(키 바인딩 창)이 false 로 액션을 끕니다. */
        virtual bool needsUIActions() const { return true; }
        /** @brief 핫 리로드가 문서로 트리를 새로 만든 뒤 불립니다. 코드로 덧붙인 위젯(옵션 메뉴의 행)을 다시 만드는 곳입니다. 기본은 아무것도 하지 않습니다. */
        virtual void onTreeRebuilt();
        /**
         * @brief 화면이 닫히기 시작할 때 한 번 불립니다. 닫는 길(`close` · 연 쪽의 `UIOwnedScreen` · 게임 인스턴스 끝 · UI 시스템 종료)을 가리지 않습니다.
         * @details 화면이 떠 있는 동안만 유지할 것(미리보기 되돌리기 · 세이브 막기)을 푸는 곳입니다(언리얼 `NativeDestruct`, 유니티 `OnDisable` 자리). 여기서 화면을 올리거나 닫지 않습니다. 기본은 아무것도 하지 않습니다.
         */
        virtual void onClosing();

    protected:
        /**
         * @brief 지금 도는 명령 함수가 이 누름을 받지 못했다고 알립니다. `onCommand` 가 false 로 답해 화면 디스패치가 전역 명령 표를 찾고, 거기도 없으면 경고합니다.
         * @details 명령 함수는 값을 돌려주지 않는다. 할 일을 못 한 길(스택 밖 화면 · 목록에 없는 줄 단추 · 사라진 모델)에서 이것을 부르고 돌아간다 — 그냥 `return` 하면
         *          처리한 것으로 답해 문서 · 배선 결함이 조용히 묻힌다. 일부러 버리는 누름(중복 누름)은 부르지 않는다.
         */
        void refuseCommand() { _bCommandRefused = SW_TRUE; }
        /** @brief 문서가 정한 기본 포커스 위젯을 바꿉니다(여는 값에 따라 다른 화면 — 위험한 확인 창). 화면 스택에 올리기 전에 부른다. */
        void setDefaultFocus( const hashed_string& widgetName ) { _desc._defaultFocus = widgetName; }
        /** @brief 이 화면 트리에서 포커스를 가진 위젯입니다. 포커스가 다른 화면에 있거나 UI 시스템에 묶이지 않았으면 nullptr 입니다. */
        const Widget* findFocusedWidget() const;
        /** @brief 트리에 없는 위젯(코드가 지운 행)에 붙은 바인딩 식을 제거합니다. 제거했으면 다음 바인딩 단계가 다시 연결합니다. */
        void removeOrphanBindings();
        /** @brief 문서의 가상 목록 @p pName 을 찾습니다. 없으면 오류를 남기고 nullptr 입니다(문서가 틀렸다). 판 번호를 적는 화면은 못 찾았을 때 그 판을 그린 것으로 적어 프레임마다 같은 오류를 되풀이하지 않게 한다. */
        [[nodiscard]] ListViewWidget* findListView( const utf8* pName );
        /** @brief 지금 도는 명령을 낸 위젯(`getCommandSource`)이 목록 @p pListName 의 몇 번째 항목인지입니다. 목록이 없거나 그 줄이 낸 명령이 아니면 nullopt 입니다. */
        [[nodiscard]] optional<uint32> findCommandRow( const utf8* pListName ) const;
        /** @brief 바인딩 식 하나를 추가합니다(코드로 만든 화면용이며, 문서 화면은 `UISubsystem::openScreen` 이 넣습니다). 다음 바인딩 단계가 다시 연결합니다. */
        FUNCTION( TestCallable )
        void addBinding( const UIBindingDef& binding );
        /**
         * @brief 지금 도는 명령 함수를 부른 위젯입니다(Qt `QObject::sender()` 자리). 명령 함수 밖에서는 nullptr 입니다.
         * @details 명령 함수는 인자가 없다. 같은 명령을 여러 단추가 내는 화면(목록의 줄 · 탭 · 휠 칸)이 누른 단추를 이것으로 가린다.
         */
        FUNCTION( TestCallable )
        Widget* getCommandSource() const { return _pCommandSource; }

    private:
        /** @brief 닫는 중으로 적고 처음이면 `onClosing` 을 부릅니다. `_bClosing` 을 세우는 길은 모두 여기를 지납니다. */
        void markClosing();
        /** @brief 문서를 지은 결과에서 문서 경로 · 바인딩 식 · 스타일 시트 경로 · 애니메이션을 받습니다. 애니메이션은 등록만 하고, 재생 중이던 것(닫기 포함)과 트윈은 멈춥니다. 트리는 생성자나 `rebuildTree` 가 받는다. */
        void assignContent( UIScreenContent&& content );
        /** @brief 문서를 다시 지은 결과로 트리를 갈아 끼웁니다. 뷰모델은 그대로 가지고 다음 바인딩 단계가 다시 연결합니다. 화면 서술(`getDesc`)은 바꾸지 않는다 — 스택 순서가 흔들리지 않고, 다음에 열 때 새 서술을 쓴다. */
        void rebuildTree( UIScreenContent&& content );
        /** @brief 스타일 세트를 @p listSheet(앞의 것이 먼저) 로 다시 세우고 트리 전체를 다시 맞추게 합니다. */
        void setStyleSheets( vector<shared_ptr<const UIStyleSheetAsset>> listSheet );

    private:
        friend class UIScreenStack;     // 올리고 닫으며 핸들 · 닫힘 · 덮일 때의 포커스를 적는다
        friend class UIScreenDocuments; // 문서로 지은 결과와 스타일 시트를 넣는다

    private:
        WidgetTree                   _tree;
        UIScreenDef                  _desc;
        string                       _documentPath;     ///< 생성한 문서입니다(코드로 만들었으면 빈 문자열).
        AssetTagSet                  _assetTagOverride; ///< 문서 변형의 태그(`getAssetTagOverride`). 비면 엔진 판
        hashed_string                _themeOverride;    ///< 이 화면만 쓰는 테마(`UIScreenDocuments::setThemeOverride`). 비면 지금 테마
        vector<UIBindingDef>         _listBinding;      ///< 문서에서 분리한 바인딩 식입니다.
        vector<string>               _listStyleSheet;   ///< 문서와 조각이 지정한 스타일 시트입니다.
        unique_ptr<UIStyleResolver>  _styleResolver;    ///< 테마, 문서 시트 순서의 스타일 세트입니다(`setStyleSheets`).
        unique_ptr<UIBindingManager> _bindingManager;   ///< 바인딩 식을 해석한 것입니다(뷰모델, 설정과 위젯 필드를 연결합니다).
        UIAnimationPlayer            _animationPlayer;  ///< 문서 애니메이션과 코드 트윈 재생기입니다(트리를 가리키므로 `_tree` 뒤에 생성합니다).
        UIScreenStack*               _pScreenStack;     ///< 이 화면을 올린 스택입니다(올리기 전 · 스택 밖 화면은 nullptr).
        Widget*                      _pCommandSource;   ///< 지금 도는 명령 함수를 부른 위젯(`getCommandSource`). `onCommand` 가 그 호출 동안만 건다
        UIScreenHandle               _handle;
        uint8                        _bClosing;
        uint8                        _bCommandRefused; ///< 지금 도는 명령 함수가 거절했다(`refuseCommand`). `onCommand` 가 그 호출 동안만 읽는다
        WidgetID                     _lastFocused;     ///< 다른 화면에 덮일 때의 포커스 위젯입니다. 다시 활성이 되면 돌려줍니다.

    private:
        /** @brief 명령 → 처리 함수입니다(`registerCommand`). 맨 끝 멤버라 먼저 사라져 남은 등록 구독을 무효화한다. */
        RegistrationList<UICommandDelegate> _commandRegistry{ "UIScreen commands", RegistrationOrder::Insertion, TextCase::IgnoreCase };
    };
} // namespace sw
