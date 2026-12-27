/**
 * @file InputMapSourceList.h
 * @brief 게임의 입력 맵 묶음입니다 — `*.gamesettings.xml` 의 `<inputMap path>` 줄들을 읽는 차례로 늘어놓습니다.
 * @details 차례는 적은 줄 차례(공통 묶음, 맨 끝이 게임 차이)입니다. 게임 차이가 맨 뒤라 공통 액션을 덮거나 지울 수 있습니다.
 *          묶음의 규칙은 `docs/agents/DataInheritance.md` "입력 맵 묶음" 절.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class InputMap;
    class XMLNode;

    /**
     * @brief `*.gamesettings.xml` 의 묶음 줄(`<inputMap path="guid:…"/>`) 하나입니다.
     * @details 예전에는 요소 글(`<inputMap>경로</inputMap>`)을 손으로 읽어 경로 칸을 이름 손 표가 따로 적었다 — 리플렉션 칸이라 참조 검사 · 옮기기가 칸을 안다.
     */
    REFLECT()
    struct SW_API InputMapSourceLine
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _path;
    };

    /**
     * @struct InputMapSourceList
     * @brief 게임 설정 파일에서 맵 묶음을 만들어 읽습니다. 게임 시작 · 쿠킹 · 테스트 · 입력 맵 패널이 같은 길을 씁니다.
     */
    struct SW_API InputMapSourceList
    {
        /** @brief `*.gamesettings.xml` 안 줄의 요소 이름입니다. 여러 줄이고 적은 차례대로 읽습니다. */
        static constexpr const utf8* kSettingsElement = "inputMap";

        /** @brief @p settingsAssetID 가 게임 설정 파일이면 true 입니다(패널의 경로 칸이 맵 파일과 묶음을 가른다). */
        [[nodiscard]] static bool isSettingsFile( string_view settingsAssetID );
        /**
         * @brief 게임 설정 파일의 `<inputMap>` 줄로 묶음 차례를 만듭니다.
         * @param outListAsset 읽는 차례입니다. 줄이 없으면 비고(입력 맵을 쓰지 않는 게임) true 입니다.
         * @return 파일을 읽지 못하거나 줄의 글이 비었으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool collectAssets( const AssetID& settingsAssetID, vector<AssetID>& outListAsset );
        /**
         * @brief 이미 연 게임 설정 문서의 루트 @p root 에서 묶음 차례를 만듭니다(@p sourceName 은 오류 글의 출처). 위 함수의 몸통이다.
         * @details 게임 설정 읽기(`GameSettings`)가 제 파싱에서 부른다 — 게임 인스턴스가 설 때 같은 파일을 묶음용으로 다시 열지 않는다. 줄의 꼴과 오류는 이 함수 하나가 안다.
         */
        [[nodiscard]] static bool collectAssets( const XMLNode& root, string_view sourceName, vector<AssetID>& outListAsset );
        /**
         * @brief 게임 설정 파일의 묶음을 @p map 에 읽습니다. 묶음이 비었으면 맵을 건드리지 않고 true 입니다.
         * @return 묶음을 읽지 못했거나 겹침이 있으면 false 입니다(`InputMap::loadSources`).
         */
        [[nodiscard]] static bool loadFromSettings( InputMap& map, const AssetID& settingsAssetID );
        /** @brief 빈 맵에 묶음을 읽어 검사만 합니다. 패널이 편집 중인 맵을 건드리기 전에 부릅니다. */
        [[nodiscard]] static bool validateSettings( const AssetID& settingsAssetID );
        /** @brief `validateSettings` 를 팩 루트 @p packRoot 의 게임 설정 파일로 부릅니다 — 쿠킹이 씬을 굽기 전에 부른다. */
        [[nodiscard]] static bool validatePack( string_view packRoot );
    };
} // namespace sw
