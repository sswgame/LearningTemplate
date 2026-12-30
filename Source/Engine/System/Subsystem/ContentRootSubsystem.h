/**
 * @file ContentRootSubsystem.h
 * @brief 콘텐츠 루트를 찾고 돌릴 게임을 고릅니다 — 엔진을 세우는 호스트(App · Server · 테스트 하네스)의 기동 단계입니다.
 * @details 에셋 경로 상태(`AssetPaths` — 경로 표 · 검색 우선순위 · 붙인 디스크 도메인 · 해석 캐시)의 유일한 주인이다. 코어 범위가 이 객체 안의
 *          `AssetPaths` 를 그 타입으로 걸어(`Engine::initialize`) 엔진 코드는 `engine::EngineScopeUtil::getSubsystem<AssetPaths>()` 로 닿고, 서비스 표가 서기 전의 기동 코드는
 *          `getAssetPaths()` 의 참조를 받는다. 언리얼의 `UAssetManager` 검색 경로 · `IPlatformFile` 마운트가 객체 상태인 것과 같은 자리다.
 *          크래시 핸들러 뒤에 선다 — 루트를 찾지 못했을 때의 진단이 로거에 남고, 그 사이에 죽어도 콜 스택이 남는다. 게임 선택(`GameSelection`)은 모듈 카탈로그 · 게임 프리셋을 읽기 전이어야 한다. 크래시 보고 프로세스는 콘텐츠 루트를
 *          쓰지 않으므로 아무것도 하지 않는다(못 찾아도 서야 한다).
 *          에셋 조건 태그(`AssetTags`)와 합성 기록 · 덮어쓰기 층(`AssetComposition`) · 읽기 · 저장 정책의 사본(`AssetIOPolicy`)도 든다 — 에셋을 읽는 길의 상태라 경로와 같은 주인이고, 엔진 기동(`Engine::initialize`)이
 *          서비스 표가 서기 전에 쿠킹 축(`platform` · `target`)을 넣어야 해 코어 범위에 있다(언리얼 Device Profile 이 엔진 초기화 앞에 서는 것과 같은 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"

namespace sw
{
    class CrashHandlerSubsystem;

    /** @class ContentRootSubsystem @brief 콘텐츠 루트 · 게임 선택 서브시스템입니다. */
    class SW_API ContentRootSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "ContentRoot", MemoryTag::EngineMisc );

        /** @brief 크래시 서브시스템은 같은 범위의 것이다(이것보다 먼저 서고 나중에 사라진다). @p pFileSource 는 호스트가 넘긴 콘텐츠 소스이고 nullptr 이면 플랫폼 기본이다(`AssetPaths::getFileSource`). */
        ContentRootSubsystem( CrashHandlerSubsystem& crashHandler, const IContentFileSource* pFileSource );

        ContentRootSubsystem( const ContentRootSubsystem& )            = delete;
        ContentRootSubsystem& operator=( const ContentRootSubsystem& ) = delete;

        /** @brief 콘텐츠 루트를 못 찾거나 빌드의 게임을 읽지 못하면 `Failed` 입니다(진단은 로거에 남는다). */
        SubsystemInitResult     initializeSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 이 서브시스템이 소유한 에셋 경로 상태입니다. 서비스 표가 서기 전의 기동 코드(`Engine::initialize` 의 호스트 타깃)가 이것으로 받는다. */
        AssetPaths& getAssetPaths() { return _assetPaths; }
        /** @brief 이 서브시스템이 소유한 에셋 조건 태그입니다(서비스 표가 서기 전의 기동 코드가 받는다). */
        AssetTags& getAssetTags() { return _assetTags; }
        /** @brief 이 서브시스템이 소유한 합성 기록 · 덮어쓰기 층입니다. */
        AssetComposition& getAssetComposition() { return _assetComposition; }
        /** @brief 이 서브시스템이 소유한 에셋 읽기 · 저장 정책의 사본입니다. */
        AssetIOPolicy& getAssetIOPolicy() { return _assetIOPolicy; }

    private:
        CrashHandlerSubsystem& _crashHandler;
        AssetIOPolicy          _assetIOPolicy;    ///< 읽기 · 저장 정책의 사본(상속 깊이 상한 · 정체성 규칙)
        AssetComposition       _assetComposition; ///< 합성 기록 · 층 목록(`_assetPaths` 가 뗀 도메인을, `_assetTags` 가 바뀐 태그를 알린다 — 둘보다 먼저 선다)
        AssetPaths             _assetPaths;       ///< 경로 상태 전부 — 이 프로세스의 엔진에서 하나다
        AssetTags              _assetTags;        ///< 에셋 조건 태그
        /** @brief 뗀 디스크 도메인의 합성 기록을 지우는 구독입니다. 경로(콘텐츠 층)는 합성 기록(직렬화 층)을 모르므로 둘을 가진 이 객체가 잇는다. 두 객체보다 늦게 서고 먼저 걷힌다. */
        Subscription _domainUnmountedSubscription;
        Subscription _fileSourceSubscription; ///< 호스트의 콘텐츠 소스를 건 구독. `_assetPaths` 보다 먼저 걷힌다
    };
} // namespace sw
