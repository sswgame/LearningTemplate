/**
 * @file UIDocumentCacheSubsystem.h
 * @brief 읽어 둔 UI 문서와 스타일 시트를 경로별로 나눠 주는 캐시입니다(에셋 종류 `UIDocument` · `UIStyleSheet`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/UI/Document/UITextAssetCache.h"

namespace sw
{
    struct UIDocumentAsset;
    struct UIStyleSheetAsset;

    /**
     * @class UIDocumentCacheSubsystem
     * @brief UI 문서(`*.ui.xml`)와 스타일 시트(`*.uistyle.xml`)를 경로별로 보관하고 파싱한 에셋을 나눠 줍니다. 같은 문서로 화면을 여러 번 열어도 파일은 한 번만 읽습니다.
     * @details 엔진 범위 서브시스템 `UIDocuments` 다(`engine::getSubsystem<UIDocumentCacheSubsystem>()`) — 화면 스택(`UISubsystem`) · 오프스크린 화면 · 알림 · 옵션 메뉴 · 테마 · 에디터 미리보기가
     *          같은 캐시를 읽으므로 화면 스택의 값 멤버가 아니다(언리얼 에셋 레지스트리 · Godot `ResourceLoader` 캐시처럼 화면과 수명이 따로다).
     *          문서와 시트는 시작 · 정지 · 의존 · 호스트가 같아 서브시스템 하나가 캐시 둘을 든다. 기동이 둘 다 에셋 캐시 레지스트리(`AssetManager`)에 올린다(종료 · 진단 · 핫 리로드가 다른 캐시와 같은 길이다).
     *          찾는 순서, 실패, 다시 읽기 규칙은 `UITextAssetCache` 를 따른다. 게임 스레드에서만 쓴다.
     *          캐시는 상속하지 않고 값 멤버로 가진다(`SharedAssetCacheSubsystem` 과 같은 모양 — 레지스트리에는 멤버를 올린다).
     */
    class SW_API UIDocumentCacheSubsystem final : public Subsystem
    {
    public:
        UIDocumentCacheSubsystem();
        ~UIDocumentCacheSubsystem() override;

        // Subsystem — 기동이 에셋 캐시 레지스트리에 올리고 종료가 내린다.
        /** @brief 서브시스템 이름입니다. */
        static constexpr const utf8* kSubsystemName = "UIDocuments";
        SubsystemInitResult          initializeSubsystem() override;
        void                         shutdownSubsystem() override;
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }
        /** @brief 에셋 캐시 레지스트리(`Asset`)에 오른다. */
        span<const utf8* const> getSubsystemDependencies() const override;
        SubsystemHostMask       getSubsystemHost() const override { return EngineSubsystemHost::kClient; }

        /**
         * @brief 문서를 나눠 받습니다. 처음이면 읽고 파싱합니다.
         * @return 읽지 못하거나 파싱이 실패하면 오류(`<경로>:<줄>: <이유>`)입니다. 실패는 캐시에 남기지 않습니다(고치면 다음 요청이 다시 읽는다).
         */
        expected<shared_ptr<const UIDocumentAsset>> acquireDocument( string_view path );
        /** @brief `acquireDocument` 와 같되 엔진 태그에 @p tagOverride 의 축을 바꿔 끼워 합친 변형입니다(에디터 UI 미리보기 — `UITextAssetCache` 의 변형). 빈 집합이면 엔진 판입니다. */
        expected<shared_ptr<const UIDocumentAsset>> acquireDocument( string_view path, const AssetTagSet& tagOverride );
        /** @brief 시트를 나눠 받습니다. 규칙은 `acquireDocument` 와 같습니다. */
        expected<shared_ptr<const UIStyleSheetAsset>> acquireStyleSheet( string_view path );
        /** @brief `acquireStyleSheet` 의 변형 판입니다(@p tagOverride 가 빈 집합이면 엔진 판). */
        expected<shared_ptr<const UIStyleSheetAsset>> acquireStyleSheet( string_view path, const AssetTagSet& tagOverride );
        /** @brief 파일 대신 읽을 문서 텍스트를 경로에 등록합니다(테스트와 도구용). 이미 읽어 둔 그 경로의 문서는 버립니다. */
        void registerMemoryDocument( string_view path, string_view text ) { _documents.registerMemoryText( path, text ); }
        /** @brief 파일 대신 읽을 시트 글을 경로에 겁니다(테스트). 이미 읽어 둔 그 경로는 버립니다. */
        void registerMemorySheet( string_view path, string_view text ) { _styleSheets.registerMemoryText( path, text ); }
        /** @brief 문서 글을 읽어 파싱한 횟수입니다(캐시가 파일을 한 번만 읽는지 테스트가 본다). */
        const DevCounter& getDocumentParseCount() const { return _documents.getParseCount(); }
        /** @brief 다시 읽어 바꾼 문서를 알리는 칸입니다(`UITextAssetCache::onReloaded`). */
        UIAssetReloadedEvent& onDocumentReloaded() { return _documents.onReloaded(); }
        /** @brief 다시 읽어 바꾼 시트를 알리는 칸입니다(`UITextAssetCache::onReloaded`). */
        UIAssetReloadedEvent& onStyleSheetReloaded() { return _styleSheets.onReloaded(); }

    private:
        UITextAssetCache _documents;              ///< 문서 캐시(레지스트리에 오르는 에셋 캐시)
        UITextAssetCache _styleSheets;            ///< 스타일 시트 캐시(레지스트리에 오르는 에셋 캐시)
        Subscription     _documentRegistration;   ///< 문서 캐시의 레지스트리 등록 구독(기동이 받고 종료가 놓는다 — 캐시보다 먼저 풀린다, 나중에 선언)
        Subscription     _styleSheetRegistration; ///< 스타일 시트 캐시의 레지스트리 등록 구독

        SW_SUBSYSTEM_SLOT( UIDocumentCacheSubsystem, Required, HostOnly );
    };
} // namespace sw
