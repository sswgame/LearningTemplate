/**
 * @file GamePackDataUtil.h
 * @brief 게임 팩 안 데이터의 자리를 팩 매니페스트(`ContentPackManifest`)에서 찾는 도우미입니다.
 * @details 게임 코드와 에디터 확장은 경로를 적지 않고 카탈로그 타입의 `kDataKind` 와 팩 루트로 자리를 얻는다. 자리는 팩 매니페스트가 종류마다 적은 GUID 다(폴더 종류는 폴더).
 *          프레임워크는 게임 이름을 모르므로 팩 루트는 부르는 쪽이 넘긴다(게임 인스턴스는 자기 `GamePack::_packRoot`, 에디터 확장은 활성 게임의 `game::getSubsystem<const GameConfig>()._packRoot.get()`).
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Game/Framework/GameFrameworkExports.h"

namespace sw
{
    /**
     * @struct GamePackDataUtil
     * @brief 팩 루트와 데이터 종류 이름으로 팩 안 데이터 자리를 찾습니다.
     */
    struct SW_GAME_API GamePackDataUtil
    {
        /**
         * @brief 팩 @p packRoot 의 매니페스트가 적은 데이터 종류 @p kindLabel 의 에셋 id(폴더 종류면 폴더)를 @p outPath 에 넣습니다. 팩 공용 줄만 본다.
         * @return 종류가 등록되지 않았거나, 매니페스트가 없거나, 그 종류를 적지 않았으면 그 이유입니다. 경로를 지어 대신 찾지 않는다.
         */
        [[nodiscard]] static expected<void> tryMakeKindPath( string_view packRoot, string_view kindLabel, string& outPath );
        /**
         * @brief `tryMakeKindPath` 와 같되, 소유 @p owner(그 미니게임 하나만 쓰는 데이터) 줄을 먼저 봅니다. 없으면 팩 공용 줄입니다.
         * @details 언리얼 Game Features 플러그인이 제 콘텐츠를 제 자리에 두는 것과 같다. 같은 종류를 팩 공용과 소유 전용 둘 다 적었으면 모호하다는 오류다.
         */
        [[nodiscard]] static expected<void> tryMakeOwnedKindPath( string_view packRoot, string_view owner, string_view kindLabel, string& outPath );
        /**
         * @brief 종류 @p fromKind 의 파일 @p assetID 와 같은 팩에 있는 종류 @p toKind 의 파일 경로를 @p outPath 에 만듭니다(공원 배치 → 같은 팩의 코스터 레이아웃).
         * @details 팩 루트는 @p assetID 에서 @p fromKind 의 접미를 뗀 것이다. 두 종류가 같은 팩에 있다는 사실은 두 종류의 접두가 같다는 데이터로 확인한다.
         *          그래서 테스트 도메인(`ScopedScratchDomain`)의 팩도 같은 규칙으로 풀린다.
         * @return 종류가 없거나, 두 종류가 팩 안 파일 종류(`/…` 접미)가 아니거나, 접두가 다르거나, @p assetID 가 @p fromKind 의 접미로 끝나지 않으면 그 이유입니다.
         */
        [[nodiscard]] static expected<void> tryMakeSiblingKindPath( string_view assetID, string_view fromKind, string_view toKind, string& outPath );
        /** @brief 팩 @p packRoot 안의 에셋 @p assetID 가 든 팩 바로 아래 폴더 이름입니다(`game/playground/themepark/maps/park.scene.xml` → `themepark`). 팩 밖이거나 팩 바로 아래 파일이면 빈 글입니다. */
        [[nodiscard]] static string_view findOwnerFolder( string_view packRoot, string_view assetID );
    };
} // namespace sw
