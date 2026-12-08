/**
 * @file IAssetKindSource.h
 * @brief 팩이 선언한 데이터 종류(카탈로그 · 게임 설정)를 묻는 칸입니다. 종류 판정(`AssetTypeRegistry` · `AssetRefBase`)은 이 칸만 보고, 채우는 쪽은 위 층의 팩 매니페스트 모음이다.
 * @details 콘텐츠 층이 직렬화 층(매니페스트 읽기)을 include 하지 않는 의존 역전이다. 언리얼 AssetRegistry 가 모듈 등록으로 채워지는 것과 같은 꼴이다.
 *          칸이 비었는데 판정을 부르면 경로 규칙으로 대신 가르지 않고 멈춘다(`engine::getSubsystem`).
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
        string _packRoot; ///< 선언한 팩 루트(`game/playground`)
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
        /** @brief 팩 @p packRoot 의 종류 @p kind(소유 @p owner 줄이 먼저)를 에셋 id 로 풉니다. 줄이 없거나 모호하면 그 이유입니다. */
        [[nodiscard]] virtual expected<string> resolveKind( string_view packRoot, string_view kind, string_view owner ) const = 0;

        SW_SUBSYSTEM_SLOT( IAssetKindSource, Required ); // 판정은 이 칸 없이 경로로 대신 가르지 않는다
    };
} // namespace sw
