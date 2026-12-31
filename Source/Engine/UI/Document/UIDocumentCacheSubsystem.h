/**
 * @file UIDocumentCacheSubsystem.h
 * @brief 읽어 둔 UI 문서와 스타일 시트를 경로별로 나눠 주는 캐시입니다(에셋 종류 `UIDocument` · `UIStyleSheet`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/UI/Document/UITextAssetCache.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct UIBindingDef;
    struct UIDocumentAsset;
    struct UIStyleSheetAsset;
    struct TypeInfo;

    class Widget;

    /**
     * @class UIDocumentCacheSubsystem
     * @brief UI 문서(`*.ui.xml`)와 스타일 시트(`*.uistyle.xml`)를 경로별로 보관하고 파싱한 에셋을 나눠 줍니다. 같은 문서로 화면을 여러 번 열어도 파일은 한 번만 읽습니다.
     * @details 엔진 범위 서브시스템 `UIDocuments` 다(`engine::EngineScopeUtil::getSubsystem<UIDocumentCacheSubsystem>()`) — 화면 스택(`UISubsystem`) · 오프스크린 화면 · 알림 · 옵션 메뉴 · 테마 · 에디터 미리보기가
     *          같은 캐시를 읽으므로 화면 스택의 값 멤버가 아니다(언리얼 에셋 레지스트리 · Godot `ResourceLoader` 캐시처럼 화면과 수명이 따로다).
     *          문서와 시트는 시작 · 정지 · 의존 · 호스트가 같아 서브시스템 하나가 캐시 둘을 든다. 기동이 둘 다 에셋 캐시 레지스트리(`AssetManager`)에 올린다(종료 · 진단 · 핫 리로드가 다른 캐시와 같은 길이다).
     *          찾는 순서, 실패, 다시 읽기 규칙은 `UITextAssetCache` 를 따른다. 읽기(`loadDocument` · `loadStyleSheet` · `collectDocumentChain`)는 워커에서도 부르고, 나머지는 게임 스레드에서만 쓴다.
     *          캐시는 상속하지 않고 값 멤버로 가진다(`SharedAssetCacheSubsystem` 과 같은 모양 — 레지스트리에는 멤버를 올린다).
     */
    REFLECT( DevReflect )
    class SW_API UIDocumentCacheSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        UIDocumentCacheSubsystem();
        ~UIDocumentCacheSubsystem() override;

        // Subsystem — 기동이 에셋 캐시 레지스트리에 올리고 종료가 내린다.
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "UIDocuments", MemoryTag::UI );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;
        SubsystemInitResult                initializeSubsystem() override;
        void                               shutdownSubsystem() override;
        /** @brief 에셋 캐시 레지스트리(`Asset`)에 오른다. */
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 문서를 나눠 받습니다. 처음이면 읽고 파싱합니다.
         * @param tagOverride 엔진 태그에 이 축을 바꿔 끼워 합친 변형을 받습니다(에디터 UI 미리보기 — `UITextAssetCache` 의 변형). 빈 집합이면 엔진 판입니다.
         * @return 읽지 못하거나 파싱이 실패하면 오류(`<경로>:<줄>: <이유>`)입니다. 실패는 캐시에 남기지 않습니다(고치면 다음 요청이 다시 읽는다).
         */
        expected<shared_ptr<const UIDocumentAsset>> loadDocument( string_view path, const AssetTagSet& tagOverride = AssetTagSet{} );
        /** @brief 시트를 나눠 받습니다. 규칙 · @p tagOverride 는 `loadDocument` 와 같습니다. */
        expected<shared_ptr<const UIStyleSheetAsset>> loadStyleSheet( string_view path, const AssetTagSet& tagOverride = AssetTagSet{} );
        /**
         * @brief 문서 @p path(엔진 판)로 깊이 @p parentDepth 의 패널 아래에 붙일 위젯 조각을 짓습니다. 문서의 바인딩은 @p outListBinding 뒤에 덧붙입니다.
         * @details @p namePrefix 가 비지 않으면 이름 있는 위젯마다 `makePrefixedName( 접두, 이름 )` 으로 바꾼다 — 같은 견본을 여러 번 붙여도 트리의 이름이 겹치지 않는다
         *          (옵션 메뉴의 행, 알림 항목). 이름 없는 위젯은 그대로다.
         * @return 읽기 · 파싱 · 짓기가 실패하면 오류입니다.
         */
        expected<unique_ptr<Widget>> instantiateFragment( string_view path, uint32 parentDepth, string_view namePrefix, vector<UIBindingDef>& outListBinding );
        /** @brief 조각 접두 @p prefix 를 붙인 위젯 이름 `<접두>.<이름>` 입니다(`instantiateFragment` 가 바꾼 이름을 찾는 쪽이 같은 규칙을 쓴다). */
        static string makePrefixedName( string_view prefix, string_view name );

        /** @brief 문서 하나와 그것이 끼운 조각 문서 연쇄입니다(`collectDocumentChain`). */
        struct DocumentChain
        {
            vector<string> _listDocument{};   ///< 문서 경로(너비 우선, 읽지 못한 문서의 경로도 든다)
            vector<string> _listStyleSheet{}; ///< 읽은 문서의 스타일 시트 경로(문서의 것 다음에 조각의 것)
        };
        /** @brief 문서 @p rootPath 에서 시작해 조각 연쇄를 읽으며 너비 우선으로 모읍니다(이미 본 문서와 시트는 건너뜁니다). 조각은 @p tagOverride 변형에서 찾습니다. */
        DocumentChain collectDocumentChain( string_view rootPath, const AssetTagSet& tagOverride = AssetTagSet{} );
        /** @brief 문서 @p path(엔진 판)와 그 조각 문서 · 스타일 시트를 읽어 둡니다. */
        void preloadDocument( string_view path );
        /**
         * @brief 설정 표 @p pSettings(형식 @p type)의 경로 칸 가운데 UI 문서를 `preloadDocument` 합니다(시작할 때 — 확인 창 · 알림 · 메뉴를 처음 여는 프레임이 읽지 않는다).
         * @details 리플렉션으로 훑으므로 표에 문서 칸을 더해도 여기를 고치지 않는다.
         */
        void preloadSettingsDocuments( const TypeInfo& type, const void* pSettings );

        /** @brief 다시 읽어 바꾼 문서를 알리는 칸입니다(`UITextAssetCache::onReloaded`). */
        UIAssetReloadedEvent& onDocumentReloaded() { return _documents.onReloaded(); }
        /** @brief 다시 읽어 바꾼 시트를 알리는 칸입니다(`UITextAssetCache::onReloaded`). */
        UIAssetReloadedEvent& onStyleSheetReloaded() { return _styleSheets.onReloaded(); }

    private:
        PROPERTY( NoSave )
        UITextAssetCache _documents; ///< 문서 캐시(레지스트리에 오르는 에셋 캐시. 테스트가 개발 구성 칸으로 파싱 횟수를 읽는다)
        PROPERTY( NoSave )
        UITextAssetCache _styleSheets;            ///< 스타일 시트 캐시(레지스트리에 오르는 에셋 캐시. 테스트가 개발 구성 칸으로 읽는다)
        Subscription     _documentRegistration;   ///< 문서 캐시의 레지스트리 등록 구독(기동이 받고 종료가 놓는다 — 캐시보다 먼저 풀린다, 나중에 선언)
        Subscription     _styleSheetRegistration; ///< 스타일 시트 캐시의 레지스트리 등록 구독

        SW_SUBSYSTEM_SLOT( UIDocumentCacheSubsystem, Required, HostOnly );
    };
} // namespace sw
