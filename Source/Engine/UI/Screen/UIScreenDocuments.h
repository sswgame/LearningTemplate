/**
 * @file UIScreenDocuments.h
 * @brief 화면의 문서 묶음(`UIScreenDocuments`)입니다. UI 문서로 화면 트리를 짓고, 문서 · 스타일 시트 · 위젯 겉모습 · 테마가 바뀌면 화면을 다시 맞춥니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/UI/Document/UIBindingDef.h"
#include "Engine/UI/Screen/UIScreenDef.h"
#include "Engine/UI/WidgetTree/Widget.h"

namespace sw
{
    class UIDocumentCacheSubsystem;
    class UIDocumentBuild;
    class UIScreen;
    class UIScreenDocuments;
    class UIScreenStack;
    class UISubsystem;
    class UIThemeSubsystem;
    class UIWidgetSkinSubsystem;
    struct UIDocumentAsset;
    struct UIAnimation; ///< 이 헤더를 끄는 `UISubsystem.h` 가 애니메이션 · 곡선 헤더까지 끌지 않게 전방 선언한다(그래서 `UIScreenContent` 의 생성 · 이동 · 소멸은 .cpp 에 있다)

    /**
     * @struct UIScreenContent
     * @brief 문서 하나를 지은 결과입니다(`UIScreenDocuments::instantiate`). 화면을 짓는 길과 다시 짓는 길이 이 값 하나를 화면에 넘깁니다.
     * @details 문서에서 화면으로 가는 것이 늘면 이 구조체와 채우는 곳 · `UIScreen::assignContent` 가 바뀐다 — 부르는 쪽은 값을 넘길 뿐이다.
     */
    struct SW_API UIScreenContent
    {
        UIScreenDef          _desc{};             ///< 화면 서술(짓는 길만 쓴다 — 다시 지을 때는 화면의 것을 둔다)
        unique_ptr<Widget>   _root{};             ///< 위젯 트리의 루트
        string               _documentPath{};     ///< 문서 경로(정규화한 것)
        AssetTagSet          _assetTagOverride{}; ///< 지은 변형의 태그(빈 집합이면 엔진 판)
        vector<UIBindingDef> _listBinding{};      ///< 문서에서 분리한 바인딩 식
        vector<string>       _listStyleSheet{};   ///< 문서와 조각의 스타일 시트 경로(문서의 것 다음에 조각의 것)
        vector<UIAnimation>  _listAnimation{};    ///< 문서 애니메이션

        UIScreenContent();
        ~UIScreenContent();
        UIScreenContent( UIScreenContent&& other ) noexcept;
    };

    /**
     * @class UIScreenBuild
     * @brief 문서로 화면 내용을 짓는 일을 조각으로 나눈 것입니다. 부르는 쪽이 `step` 을 되풀이하고, 끝나면 `takeContent` 를 `UISubsystem::openScreen` 에 넘깁니다.
     * @details 플레이 시작처럼 한 프레임에 여러 일이 몰리는 자리가 위젯 트리를 여러 프레임에 나눠 만들 때 쓴다. 한 번에 짓는 `UIScreenDocuments::createScreen` 도 이것을 끝까지 돌린다.
     *          짓는 사이 문서 · 위젯 겉모습이 바뀌거나 모듈을 내리면 문서 묶음이 만들던 위젯을 버리게 하고, 다음 조각이 처음부터 다시 짓는다. UI 가 먼저 내려가면 다음 조각이 결과 없이 끝난다.
     */
    class SW_API UIScreenBuild final
    {
    public:
        /** @param tagOverride 문서 변형의 태그입니다(`UIScreenDocuments::createScreen` 과 같다). */
        UIScreenBuild( UIScreenDocuments& documents, string_view documentPath, const AssetTagSet& tagOverride );
        ~UIScreenBuild();
        UIScreenBuild( const UIScreenBuild& )            = delete;
        UIScreenBuild& operator=( const UIScreenBuild& ) = delete;

        /** @brief 조각 하나(문서 받기, 위젯 하나, 마무리 가운데 하나)를 합니다. 할 일이 남았으면 true 입니다. 짓지 못하면 오류를 로그에 남기고 false 입니다. */
        [[nodiscard]] bool step();
        /** @brief 다 지은 내용을 넘깁니다. `step` 이 false 를 준 뒤에 부르고, 짓지 못했으면 nullopt 입니다. */
        [[nodiscard]] optional<UIScreenContent> takeContent();

    private:
        friend class UIScreenDocuments; // 바뀜 알림에서 만들던 것을 버리고, 내려갈 때 연결을 끊는다

        /** @brief 만들던 것을 버립니다. 다음 `step` 이 문서부터 다시 받는다. */
        void restart();

    private:
        UIScreenDocuments*                _pDocuments; ///< 문서 묶음(내려가면 nullptr — `UIScreenDocuments::unbind`)
        string                            _documentPath;
        AssetTagSet                       _tagOverride;
        shared_ptr<const UIDocumentAsset> _pDocument;  ///< 짓는 문서(`_pTreeBuild` 이 빌려 쓴다)
        unique_ptr<UIDocumentBuild>       _pTreeBuild; ///< 만들던 트리
        optional<UIScreenContent>         _content;    ///< 다 지은 내용
    };

    /**
     * @class UIScreenDocuments
     * @brief 문서(`.ui.xml`)로 화면을 짓고 다시 짓는 일을 맡습니다. 문서 캐시 · 스타일 시트 캐시 · 위젯 겉모습 · 테마의 바뀜 알림을 받아 스택의 화면을 다시 맞춥니다.
     * @details 언리얼 UMG 의 위젯 블루프린트 재컴파일 뒤 인스턴스 재구성, 유니티 UI Toolkit 의 `VisualTreeAsset` 라이브 리로드 자리다.
     *          화면 스택(`UIScreenStack`)과 입력 · 레이아웃 컨텍스트는 소유자 `UISubsystem` 의 것을 빌린다(포커스 · 스크롤을 이름으로 이어 가는 데 쓴다).
     */
    class SW_API UIScreenDocuments final
    {
    public:
        UIScreenDocuments( UISubsystem& ui, UIScreenStack& screens );
        ~UIScreenDocuments();
        UIScreenDocuments( const UIScreenDocuments& )            = delete;
        UIScreenDocuments& operator=( const UIScreenDocuments& ) = delete;

        /** @brief 캐시 · 테마 서브시스템을 찾아 들고 바뀜 알림 넷을 겁니다(기동). */
        void bind( UIDocumentCacheSubsystem& documents, UIWidgetSkinSubsystem& widgetSkin, UIThemeSubsystem& themes );
        /** @brief 알림을 놓고 서브시스템을 잊습니다(종료). */
        void unbind();

        /**
         * @brief 문서 @p documentPath 로 화면 클래스 @p ScreenType 을 짓습니다. 어디에도 걸지 않은 화면이라 핸들과 스타일은 스택에 올리거나(`UISubsystem::pushScreen`) 스택 밖 화면으로 걸 때(`registerExternalScreen`) 받는다.
         * @param tagOverride 문서 변형의 태그입니다(`setAssetTagOverride` 와 같은 것 — 처음부터 그 변형으로 지어 엔진 판을 지었다가 버리지 않는다). 빈 집합이면 엔진 판입니다.
         * @details 생성자는 `( const UIScreenDef&, unique_ptr<Widget> )` 형태입니다. 문서 애니메이션은 등록만 한다 — `Open` 은 스택에 올릴 때 튼다.
         * @return 읽지 못하거나 지을 수 없으면(모르는 타입, 속성, 값) nullptr 이며, 오류(파일, 줄)를 로그에 남깁니다.
         */
        template <typename ScreenType>
        [[nodiscard]] unique_ptr<ScreenType> createScreen( string_view documentPath, const AssetTagSet& tagOverride = AssetTagSet{} )
        {
            optional<UIScreenContent> content = instantiate( documentPath, tagOverride );
            if ( content.has_value() == false )
                return nullptr;
            return createScreen<ScreenType>( std::move( *content ) );
        }
        /** @brief 다 지은 내용 @p content(`UIScreenBuild::takeContent`)로 화면 클래스 @p ScreenType 을 만듭니다. 문서 경로를 받는 판과 같은 화면이다. */
        template <typename ScreenType>
        [[nodiscard]] unique_ptr<ScreenType> createScreen( UIScreenContent&& content )
        {
            unique_ptr<ScreenType> screen = sw::make_unique<ScreenType>( content._desc, std::move( content._root ) );
            screen->assignContent( std::move( content ) );
            return screen;
        }
        /** @brief 나눠 짓던 화면(`UIScreenBuild`)이 만들던 위젯을 모두 버리게 합니다. 그 위젯 타입의 코드가 내려가기 전(모듈 내림)과 문서가 바뀐 뒤에 부릅니다. */
        void restartBuilds();
        /** @brief 화면 @p screen 의 스타일 세트를 화면의 테마(정하지 않았으면 지금 테마) 시트, 문서 시트 순서로 다시 세웁니다. 읽지 못한 시트는 오류를 남기고 뺀다. */
        void applyStyle( UIScreen& screen );
        /**
         * @brief 화면 @p screen 의 문서 변형 태그를 @p tagOverride 로 바꿉니다. 바뀌었으면 문서로 다시 짓고 true 입니다.
         * @details 에디터 UI 미리보기가 기기 견본의 `screen` · `orientation` 을 그 화면에만 건다(`UIOffscreenScreensSubsystem::setView`).
         */
        bool setAssetTagOverride( UIScreen& screen, const AssetTagSet& tagOverride );
        /** @brief 화면 @p screen 만 쓸 테마를 @p theme(빈 이름이면 지금 테마)로 바꿉니다. 바뀌었으면 그 화면의 스타일 세트를 다시 짓고 true 입니다. */
        bool setThemeOverride( UIScreen& screen, const hashed_string& theme );
        /**
         * @brief 스택 밖 화면 @p screen 에 핸들과 스타일 세트를 주고, 바뀜 알림(문서 · 스타일 시트 · 위젯 겉모습 · 테마)이 도는 목록에 겁니다. 화면을 지우기 전에 `unregisterExternalScreen` 을 부릅니다.
         * @details 오프스크린 화면(`UIOffscreenScreensSubsystem`)과 코드로 지은 개발 화면(`DevOverlayScreensSubsystem`)이 스택 화면과 같은 다시 맞추기를 받는다. 화면이 제 테마를 들므로 알림마다 되돌릴 일이 없다.
         *          핸들은 스택과 같은 발급기에서 내, 화면의 열쇠가 하나로 모인다.
         */
        void registerExternalScreen( UIScreen& screen );
        void unregisterExternalScreen( const UIScreen& screen );
        /** @brief `bind` 가 건 테마 서비스입니다(사용자 설정 테마 따라가기는 여기에 직접 묻는다). */
        UIThemeSubsystem& getThemes() const { return *_pThemes; }

    private:
        friend class UIScreenBuild; // 문서 캐시를 쓰고 짓는 동안 목록에 오른다

        /**
         * @brief 문서 @p documentPath 를 캐시에서 찾아 짓습니다. 나눠 짓지 않는 길이 모두 여기를 지납니다(`UIScreenBuild` 를 끝까지 돌린다).
         * @param tagOverride 문서 · 조각을 찾을 변형의 태그입니다(빈 집합이면 엔진 판).
         * @return 실패하면 오류를 로그에 남기고 nullopt 입니다.
         */
        [[nodiscard]] optional<UIScreenContent> instantiate( string_view documentPath, const AssetTagSet& tagOverride );
        /** @brief 바뀜 알림이 도는 화면들입니다(스택 화면, 그다음 스택 밖 화면). */
        vector<UIScreen*> collectScreens() const;
        /**
         * @brief 문서 @p documentPath 가 바뀌었을 때 그 문서(또는 그것을 조각으로 쓰는 문서)로 연 화면을 새로 짓습니다(문서 캐시의 다시 읽기 알림).
         * @details 화면 서술(레이어, 모달 등)은 바꾸지 않는다. 스택 순서가 흔들리지 않게 하기 위해서이며, 다음에 열 때 새 서술을 쓴다.
         */
        void onDocumentReloaded( string_view documentPath );
        /** @brief 스타일 시트 @p sheetPath 가 바뀌었을 때 그 시트를 쓰는 화면의 스타일 세트를 다시 짓습니다(트리는 그대로). */
        void onStyleSheetReloaded( string_view sheetPath );
        /** @brief 엔진 위젯 기본 겉모습(`UIWidgetSkin`)이 바뀌었을 때 문서로 연 화면을 새로 지어 위젯이 새 기본값을 받게 합니다. */
        void onWidgetSkinChanged();
        /** @brief 테마가 바뀌었을 때 모든 화면의 스타일 세트를 다시 짓습니다. */
        void onThemeChanged();
        /** @brief 화면 @p screen 의 트리를 그 문서로 새로 짓습니다(포커스와 스크롤을 이름으로 이어 갑니다). 실패하면 기존 트리를 두고 false 입니다. 스택 밖 화면도 같은 길이다. */
        bool rebuildScreen( UIScreen& screen );
        /** @brief 화면 @p screen 의 문서가 조각 연쇄로 @p usedPath 를 쓰는지(자기 자신 포함) 반환합니다. 조각은 그 화면의 변형에서 찾습니다. */
        bool isDocumentUsing( const UIScreen& screen, string_view usedPath ) const;

    private:
        UISubsystem&              _ui;                             ///< 소유자(입력 라우터 · 레이아웃 컨텍스트를 빌린다)
        UIScreenStack&            _screens;                        ///< 다시 읽기 알림이 도는 화면 스택(소유자의 것)
        UIDocumentCacheSubsystem* _pDocumentCache;                 ///< 문서 · 스타일 시트 캐시(`bind` 가 받는다)
        UIThemeSubsystem*         _pThemes;                        ///< 테마
        vector<UIScreen*>         _listExternalScreen;             ///< 스택 밖 화면(`registerExternalScreen`, 소유하지 않는다)
        vector<UIScreenBuild*>    _listBuild;                      ///< 짓는 중인 화면(소유하지 않는다 — 생성자가 올리고 소멸자가 내린다)
        Subscription              _documentReloadedSubscription;   ///< 문서의 다시 읽기 알림 구독
        Subscription              _styleSheetReloadedSubscription; ///< 스타일 시트의 다시 읽기 알림 구독
        Subscription              _widgetSkinChangedSubscription;  ///< 위젯 기본 겉모습이 바뀐 알림 구독
        Subscription              _themeChangedSubscription;       ///< 테마가 바뀐 알림 구독
    };
} // namespace sw
