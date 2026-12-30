/**
 * @file InputMapSourceList.h
 * @brief 게임의 입력 맵 묶음입니다 — `*.gamesettings.xml` 의 `<inputMap path>` 줄 뒤에, 등록된 기능(미니게임 목록)이 내는 맵을 잇습니다.
 * @details 차례는 설정 줄의 차례 → 등록된 기능의 맵입니다. 공통 맵이 맨 앞이라 뒤의 맵이 공통 액션을 덮거나 지울 수 있습니다.
 *          맵을 데이터로 가진 기능은 자기 .cpp 에 `InputMapSourceRegistration` 한 줄을 올린다 — 미니게임 하나를 더할 때 고치는 곳이 그 정의 줄 하나다. 엔진은 게임의 데이터 형식을 모른다.
 *          묶음의 규칙은 `docs/agents/DataInheritance.md` "입력 맵 묶음" 절.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Data/Content/AssetID.h"

namespace sw
{
    class InputMap;
    class XMLNode;

    /** @brief 팩 @p packRoot 의 게임이 싣는 맵을 @p outListAsset 끝에 더하는 함수입니다(겹쳐도 된다 — 묶음이 하나만 담는다). 데이터를 읽지 못하면 까닭을 남기고 false 입니다. */
    using InputMapSourceCollectFunction = bool ( * )( string_view packRoot, vector<AssetID>& outListAsset );

    /**
     * @struct InputMapSourceRegistration
     * @brief 제 데이터에 입력 맵을 적는 기능 하나의 등록 줄과 그 표입니다. 게임 시작 · 쿠킹 · 입력 맵 패널이 모두 이 표를 봅니다.
     * @details 정적 등록이라 GameFramework 가 올라온 뒤에 찬다. 헤드리스 쿠킹도 모듈을 올린 뒤에 돈다(`ModuleLoadPhaseSubsystem` 에 의존한다).
     */
    struct SW_API InputMapSourceRegistration
    {
        /** @brief `SW_STATIC_REGISTRATION` 이 두는 정적 등록자입니다. */
        using AutoRegister = NamedEntryAutoRegister<InputMapSourceRegistration>;

        static constexpr const utf8* kEntryType = "Input map source";

        const utf8*                   _pName{ nullptr };    ///< 기능 이름(로그)
        InputMapSourceCollectFunction _pCollect{ nullptr }; ///< 맵 목록 함수

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pCollect != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). 게임 스레드에서만 만진다. */
        static RegistrationList<const InputMapSourceRegistration>& getEntries();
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
         * @brief 게임 설정 파일의 묶음 전체(`<inputMap>` 줄 → 그 팩에 등록된 기능의 맵)를 읽는 차례로 만듭니다.
         * @param outListAsset 읽는 차례입니다. 맵이 하나도 없으면 비고(입력 맵을 쓰지 않는 게임) true 입니다. 어느 팩의 매니페스트도 적지 않은 설정 파일은 게임이 없어 줄만 담는다.
         * @return 파일을 읽지 못하거나 줄의 글이 비었거나 등록된 기능이 제 데이터를 읽지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool collectAssets( const AssetID& settingsAssetID, vector<AssetID>& outListAsset );
        /**
         * @brief 이미 연 게임 설정 문서의 루트 @p root 에서 `<inputMap>` 줄만 읽습니다(@p sourceName 은 오류 글의 출처).
         * @details 게임 설정 읽기(`GameSettings`)가 제 파싱에서 부른다 — 게임 인스턴스가 설 때 같은 파일을 묶음용으로 다시 열지 않는다. 줄의 꼴과 오류는 이 함수 하나가 안다.
         */
        [[nodiscard]] static bool readSettingsLines( const XMLNode& root, string_view sourceName, vector<AssetID>& outListAsset );
        /** @brief 팩 @p packRoot 의 게임에 등록된 기능의 맵을 @p inoutListAsset 뒤에 잇습니다. 이미 있는 맵은 다시 더하지 않는다. 기능 하나라도 제 데이터를 읽지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool appendRegistered( string_view packRoot, vector<AssetID>& inoutListAsset );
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
