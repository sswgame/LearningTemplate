/**
 * @file IAssetKindSource.h
 * @brief 팩이 선언한 데이터 종류(카탈로그 · 게임 설정)를 묻는 칸입니다. 종류 판정(`AssetTypeRegistry` · `AssetRefBase`)은 이 칸만 보고, 채우는 쪽은 위 층의 팩 매니페스트 모음이다.
 * @details 콘텐츠 층이 직렬화 층(매니페스트 읽기)을 include 하지 않는 의존 역전이다. 언리얼 AssetRegistry 가 모듈 등록으로 채워지는 것과 같은 꼴이다.
 *          칸이 비었는데 판정을 부르면 경로 규칙으로 대신 가르지 않고 멈춘다(`engine::getSubsystem`).
 *          판정은 에셋 참조를 풀 때마다 불리므로 칸은 매니페스트를 그때 읽지 않는다 — 팩을 붙이고 뗄 때(`invalidate`) 지은 GUID 표만 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    /** @brief 에셋 하나를 선언한 팩 매니페스트의 줄입니다. */
    struct AssetKindDeclaration
    {
        string _packRoot; ///< 선언한 팩 루트(`game/hub`)
        string _owner;    ///< 묶음 전용 줄이면 그 소유(미니게임), 팩 공용이면 빈 글
        string _kind;     ///< 종류 이름(`SW_ASSET_TYPE` 의 이름)
    };

    /**
     * @class IAssetKindSource
     * @brief 팩 매니페스트가 선언한 종류를 답하는 칸입니다. 파일 머리말 참고.
     */
    class SW_API IAssetKindSource
    {
    public:
        virtual ~IAssetKindSource() = default;

        /** @brief 에셋 @p assetID 를 선언한 줄을 @p outDeclaration 에 넣습니다. 어느 매니페스트도 적지 않았으면 false 입니다. */
        [[nodiscard]] virtual bool tryFindDeclaration( string_view assetID, AssetKindDeclaration& outDeclaration ) const = 0;
        /** @brief 팩 @p packRoot 가 싣는 팩 목록(그 팩 + `<Depends>` 로 닿는 팩)의 종류 @p kind(소유 @p owner 줄이 먼저)를 에셋 id 로 풉니다. 줄이 없거나 모호하면 그 이유입니다. */
        [[nodiscard]] virtual expected<string> resolveKind( string_view packRoot, string_view kind, string_view owner ) const = 0;
        /**
         * @brief 표를 다시 짓게 합니다. 팩을 붙이거나 떼고 색인을 다시 지은 뒤(`AssetManager::installAssetIndex`) 부른다. 다음 판정이 매니페스트를 한 번 다시 읽는다.
         * @details 개발 구성이면 이때 팩마다 매니페스트 파일 감시를 다시 건다(`IContentFolderWatch`) — 에디터가 매니페스트를 고치면 표가 다시 지어진다. 게임 스레드에서 부른다.
         */
        virtual void invalidate() = 0;
        /** @brief 콘텐츠 팩 목록 밖에서 붙인 팩(모드 `mods/<id>`)을 표의 팩으로 더합니다. 붙인 쪽이 색인을 다시 짓기 전에 부른다(그 뒤의 `invalidate` 가 넣는다). */
        virtual void addPackRoot( string_view packRoot ) = 0;
        /** @brief `addPackRoot` 로 더한 팩을 뺍니다. 없는 팩이면 아무 일도 하지 않는다. */
        virtual void removePackRoot( string_view packRoot ) = 0;
        /**
         * @brief 선언된 에셋의 사본 @p copyID 가 원본과 같은 선언 @p declaration 을 잇게 합니다(시나리오 사본 `scratch/…` — `AutomationScratchWorkspace`).
         * @details 사본은 팩 밖(작업 도메인)이고 GUID 도 원본과 달라 매니페스트가 답하지 못한다. 사본을 만든 쪽이 원본의 선언을 물어 이것으로 넘긴다.
         */
        virtual void declareCopy( string_view copyID, const AssetKindDeclaration& declaration ) = 0;
        /** @brief 폴더 @p copyRoot 아래 사본의 선언(`declareCopy`)을 모두 뺍니다(사본 폴더를 지울 때). */
        virtual void removeCopies( string_view copyRoot ) = 0;

        SW_SUBSYSTEM_SLOT( IAssetKindSource, Required ); // 판정은 이 칸 없이 경로로 대신 가르지 않는다
    };
} // namespace sw
