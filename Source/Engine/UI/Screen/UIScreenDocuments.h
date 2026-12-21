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

#include "Engine/UI/Document/UIBindingDef.h"
#include "Engine/UI/Screen/UIScreenDef.h"

namespace sw
{
    class AssetTagSet;
    class UIDocumentCacheSubsystem;
    class UIScreen;
    class UIScreenStack;
    class UISubsystem;
    class UIThemeSubsystem;
    class UIWidgetSkinSubsystem;
    class Widget;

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
         * @brief 문서 @p documentPath 를 캐시에서 찾아 위젯 트리를 짓습니다. 스타일 시트는 문서와 조각(끼워 넣은 순서)의 것을 모읍니다.
         * @param tagOverride 문서 · 조각을 찾을 변형의 태그입니다(빈 집합이면 엔진 판).
         * @return 실패하면 오류를 로그에 남기고 nullptr 입니다.
         */
        unique_ptr<Widget> instantiate( string_view documentPath, const AssetTagSet& tagOverride, UIScreenDef& outDesc, vector<UIBindingDef>& outListBinding, vector<string>& outListStyleSheet );
        /** @brief 문서로 지은 화면에 문서 경로 · 바인딩 · 스타일 시트를 적고 문서 애니메이션을 등록합니다(틀지 않는다). */
        void assignDocument( UIScreen& screen, string_view documentPath, vector<UIBindingDef> listBinding, vector<string> listStyleSheet );
        /**
         * @brief 문서 @p documentPath 로 화면을 짓되 스택에 올리지 않습니다. 스택 화면과 같은 번호 줄의 핸들을 주고 지금 테마로 스타일 세트를 짓습니다.
         * @return 읽지 못하거나 지을 수 없으면 nullptr 이며 오류를 로그에 남깁니다.
         */
        unique_ptr<UIScreen> createScreen( string_view documentPath );
        /** @brief 화면 @p screen 의 트리를 그 문서로 새로 짓습니다(포커스와 스크롤을 이름으로 이어 갑니다). 실패하면 기존 트리를 두고 false 입니다. 스택 밖 화면도 같은 길이다. */
        bool rebuildScreen( UIScreen& screen );
        /** @brief 화면 @p screen 의 문서가 조각 연쇄로 @p usedPath 를 쓰는지(자기 자신 포함) 반환합니다. 조각은 그 화면의 변형에서 찾습니다. */
        bool isDocumentUsing( const UIScreen& screen, string_view usedPath ) const;
        /**
         * @brief 화면 @p screen 의 문서 변형 태그를 @p tagOverride 로 바꿉니다. 바뀌었으면 문서로 다시 짓고 true 입니다.
         * @details 에디터 UI 미리보기가 기기 견본의 `screen` · `orientation` 을 그 화면에만 건다(`UIOffscreenScreensSubsystem::setView`).
         */
        bool setAssetTagOverride( UIScreen& screen, const AssetTagSet& tagOverride );
        /** @brief 화면 @p screen 만 쓸 테마를 @p theme(빈 이름이면 지금 테마)로 바꿉니다. 바뀌었으면 그 화면의 스타일 세트를 다시 짓고 true 입니다. */
        bool setThemeOverride( UIScreen& screen, const hashed_string& theme );
        /**
         * @brief 스택 밖 화면 @p screen 을 바뀜 알림(문서 · 스타일 시트 · 위젯 겉모습 · 테마)이 도는 목록에 겁니다. 화면을 지우기 전에 `unregisterExternalScreen` 을 부릅니다.
         * @details 오프스크린 화면(`UIOffscreenScreensSubsystem`)이 스택 화면과 같은 다시 맞추기를 받는다. 화면이 제 테마를 들므로 알림마다 되돌릴 일이 없다.
         *          핸들이 없는 화면(코드로 지은 개발 화면 `DevOverlayScreensSubsystem`)에는 스택과 같은 발급기에서 핸들을 내, 스택 밖 화면의 열쇠가 하나로 모인다.
         */
        void registerExternalScreen( UIScreen& screen );
        void unregisterExternalScreen( const UIScreen& screen );
        /** @brief `bind` 가 건 테마 서비스입니다(화면 스타일 다시 짓기 · 사용자 설정 테마 따라가기는 여기에 직접 묻는다). */
        UIThemeSubsystem& getThemes() const { return *_pThemes; }

    private:
        /** @brief 문서 하나와 그것이 끼운 조각 문서 연쇄입니다(`collectDocumentChain`). */
        struct DocumentChain
        {
            vector<string> _listDocument;   ///< 문서 경로(너비 우선, 읽지 못한 문서의 경로도 든다)
            vector<string> _listStyleSheet; ///< 읽은 문서의 스타일 시트 경로(문서의 것 다음에 조각의 것)
        };

        /** @brief 문서 @p rootPath 에서 시작해 조각 연쇄를 너비 우선으로 모읍니다(이미 본 문서와 시트는 건너뜁니다). 조각은 @p tagOverride 변형에서 찾습니다. */
        DocumentChain collectDocumentChain( string_view rootPath, const AssetTagSet& tagOverride ) const;
        /** @brief 화면 문서의 애니메이션을 재생기에 등록합니다. 재생 중인 애니메이션과 트윈은 멈춥니다(기존 트리의 위젯 번호를 가리키기 때문입니다). */
        void applyAnimations( UIScreen& screen );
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

    private:
        UISubsystem&              _ui;                             ///< 소유자(입력 라우터 · 레이아웃 컨텍스트를 빌린다)
        UIScreenStack&            _screens;                        ///< 다시 읽기 알림이 도는 화면 스택(소유자의 것)
        UIDocumentCacheSubsystem* _pDocumentCache;                 ///< 문서 · 스타일 시트 캐시(`bind` 가 받는다)
        UIThemeSubsystem*         _pThemes;                        ///< 테마
        vector<UIScreen*>         _listExternalScreen;             ///< 스택 밖 화면(`registerExternalScreen`, 소유하지 않는다)
        Subscription              _documentReloadedSubscription;   ///< 문서의 다시 읽기 알림 구독
        Subscription              _styleSheetReloadedSubscription; ///< 스타일 시트의 다시 읽기 알림 구독
        Subscription              _widgetSkinChangedSubscription;  ///< 위젯 기본 겉모습이 바뀐 알림 구독
        Subscription              _themeChangedSubscription;       ///< 테마가 바뀐 알림 구독
    };
} // namespace sw
