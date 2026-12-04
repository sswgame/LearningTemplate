/**
 * @file GamePackDataUtil.h
 * @brief 게임 팩 안 데이터 파일의 경로를 데이터 종류 등록 줄(`SW_ASSET_TYPE`)에서 만드는 도우미입니다.
 * @details 카탈로그 경로의 원본은 등록 줄 하나다. `"game/"` 접두와 `"/data/weapons.xml"` 접미를 가진 종류는 팩 루트(`game/playground`)에 접미를 붙인 것이 그 팩의 파일이다.
 *          게임 코드와 에디터 확장은 경로를 적지 않고 카탈로그 타입의 `kDataKind` 와 팩 루트로 경로를 얻는다. 프레임워크는 게임 이름을 모르므로 팩 루트는 부르는 쪽이 넘긴다
 *          (게임 인스턴스는 자기 `GamePack::_packRoot`, 에디터 확장은 활성 게임의 `game::getSubsystem<const GameConfig>()._packRoot.get()`).
 *          폴더 종류(접미가 확장자뿐이고 포함 규칙이 폴더인 것, 예를 들어 외형 `"/data/appearance/"`)는 팩 루트에 포함 규칙을 붙인 폴더다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Game/Framework/GameFrameworkExports.h"

namespace sw
{
    /**
     * @struct GamePackDataUtil
     * @brief 팩 루트와 데이터 종류 이름으로 팩 안 데이터 경로를 만듭니다.
     */
    struct SW_GAME_API GamePackDataUtil
    {
        /**
         * @brief 팩 @p packRoot 안의 데이터 종류 @p kindLabel 파일(또는 폴더) 경로를 @p outPath 에 만듭니다.
         * @return 종류가 등록되지 않았거나, 팩 루트가 비었거나 종류의 접두와 맞지 않거나, 종류에 팩 안 경로 규칙이 없으면 그 이유입니다.
         *         파일이 있는지는 보지 않습니다(읽는 쪽이 판단한다).
         */
        [[nodiscard]] static expected<void> tryMakeKindPath( string_view packRoot, string_view kindLabel, string& outPath );
        /**
         * @brief 종류 @p fromKind 의 파일 @p assetID 와 같은 팩에 있는 종류 @p toKind 의 파일 경로를 @p outPath 에 만듭니다(공원 배치 → 같은 팩의 코스터 레이아웃).
         * @details 팩 루트는 @p assetID 에서 @p fromKind 의 접미를 뗀 것이다. 팩이 어디 있는지(`game/` 접두)는 보지 않는다 — 파일은 이미 그 경로에서 읽혔고, 두 종류가 같은 팩에
         *          있다는 사실은 두 종류의 접두가 같다는 데이터로 확인한다. 그래서 테스트 도메인(`ScopedScratchDomain`)의 팩도 같은 규칙으로 풀린다.
         * @return 종류가 없거나, 두 종류가 팩 안 파일 종류(`/…` 접미)가 아니거나, 접두가 다르거나, @p assetID 가 @p fromKind 의 접미로 끝나지 않으면 그 이유입니다.
         */
        [[nodiscard]] static expected<void> tryMakeSiblingKindPath( string_view assetID, string_view fromKind, string_view toKind, string& outPath );
        /**
         * @brief 이미 만든 팩 공용 경로 @p inoutPath 를, 소유 폴더(`<packRoot>/<ownerFolder>/…` — 그 미니게임 하나만 쓰는 데이터)에 그 종류 파일이 있으면 그 경로로 바꿉니다.
         * @details 언리얼 Game Features 플러그인이 제 콘텐츠를 제 폴더에 두는 것과 같다. 소유 폴더가 비었거나 그곳에 없으면 @p inoutPath 를 그대로 둔다.
         * @return 같은 종류가 소유 폴더와 @p inoutPath 두 곳에 다 있으면 모호하다는 오류입니다(하나만 둔다).
         */
        [[nodiscard]] static expected<void> preferOwnedKindPath( string_view packRoot, string_view ownerFolder, string_view kindLabel, string& inoutPath );
        /** @brief 팩 @p packRoot 안의 에셋 @p assetID 가 든 팩 바로 아래 폴더 이름입니다(`game/playground/themepark/maps/park.scene.xml` → `themepark`). 팩 밖이거나 팩 바로 아래 파일이면 빈 글입니다. */
        [[nodiscard]] static string_view findOwnerFolder( string_view packRoot, string_view assetID );
    };
} // namespace sw
