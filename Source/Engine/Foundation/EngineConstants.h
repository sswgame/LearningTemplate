/**
 * @file EngineConstants.h
 * @brief 엔진 기본 상수(뷰포트 크기 · 기본 언어)와 팩 · 폴더 이름입니다. 에셋 경로는 EngineDefaultAssets(enginedefaultassets.xml)가 정합니다.
 */
#pragma once
#include "Core/Foundation/Constants.h"

namespace sw
{
    // 렌더 백엔드 계약 상수(`constant::render` — 프레임 수 · 형식 · 정렬)는 RHI 형식 값이 필요해 `RHIConstants.h` 에 있다. 분류 목록은 `Core/Foundation/Constants.h`.
    namespace constant::window
    {
        /** @brief 창을 띄우기 전 클라이언트 크기의 처음 값입니다(창 · 스왑체인 서술 · 화면 설정 요청 · 뷰포트). 실제 크기는 EngineConfig `_window` 가 정한다. */
        inline constexpr uint32 kDefaultClientWidth  = 1280;
        inline constexpr uint32 kDefaultClientHeight = 720;
        /** @brief 기본 뷰포트 크기입니다(클라이언트 크기와 같다). */
        inline constexpr float32 kDefaultViewportWidth  = static_cast<float32>( kDefaultClientWidth );
        inline constexpr float32 kDefaultViewportHeight = static_cast<float32>( kDefaultClientHeight );
    } // namespace constant::window

    namespace constant::physics
    {
        /** @brief 기본 중력 가속도의 크기(m/s²)입니다. 물리 세계 · 탄도 · 파괴 하중 · 코스터가 같은 값을 씁니다. */
        inline constexpr float32 kDefaultGravity = 9.81f;
    } // namespace constant::physics

    namespace constant::locale
    {
        /** @brief 기본 언어 코드입니다. */
        inline constexpr const utf8* kDefaultLanguage = "en_US";
    } // namespace constant::locale

    /**
     * @brief Resource 아래 팩 · 폴더 이름입니다.
     * @details XML 보다 먼저 콘텐츠 루트를 찾아야 하므로 컴파일 상수로 둡니다.
     *          파이프라인 · 셰이더 · InputMap 경로는 EngineDefaultAssets 가 정합니다.
     */
    namespace constant::path
    {
        // `inline static` 이 아니라 `inline` 이다. 네임스페이스 스코프에서 `static` 은 내부 연결을
        // 주므로 `inline` 이 하는 일이 없어지고, TU 마다 사본이 하나씩 생긴다. 위 `constant::*`
        // 블록도 `inline constexpr` 로 적는다. 한 파일에 두 철자를 두지 않는다.

        /** @brief 엔진 기본 제공 에셋 팩입니다. */
        inline constexpr const utf8* kEnginePack = "engine";
        /** @brief 게임 공용 에셋 팩입니다. */
        inline constexpr const utf8* kCommonPack = "common";
        /** @brief 활성 게임 에셋 팩입니다. */
        inline constexpr const utf8* kGamePack = "game";
        /** @brief 에디터 전용 에셋 팩입니다. */
        inline constexpr const utf8* kEditorPack = "editor";
        /**
         * @brief 게임 팩(`game/<팩>`) 앞에 오는 공용 팩입니다(낮은 우선순위가 앞). 쿠커 · 셰이더 include 루트 · 개발 명령이 이 목록 하나를 쓴다.
         * @details 개발 정책의 도메인 목록(`AssetReferenceFields` 의 `_listDomain`)에 모두 있어야 한다(`AssetReferenceFields::load` 가 본다). 배포 쿠커는 개발 정책 파일을 읽지 않아 컴파일 상수로 둔다.
         */
        inline constexpr const utf8* kArrSharedPack[] = { kEnginePack, kCommonPack };

        /** @brief 셰이더 폴더 이름입니다. */
        inline constexpr const utf8* kShaderFolder = "shaders";
        /** @brief 텍스처 폴더 이름입니다. */
        inline constexpr const utf8* kTextureFolder = "textures";
        /** @brief 씬(맵) 폴더 이름입니다. */
        inline constexpr const utf8* kMapsFolder = "maps";
        /** @brief 프리팹 폴더 이름입니다. */
        inline constexpr const utf8* kPrefabsFolder = "prefabs";
        /** @brief 데이터 테이블 폴더 이름입니다. */
        inline constexpr const utf8* kDataFolder = "data";
        /** @brief 현지화 폴더 이름입니다. */
        inline constexpr const utf8* kLocalizationFolder = "localization";
        /** @brief 프리셋 폴더 이름입니다. */
        inline constexpr const utf8* kPresetsFolder = "presets";
        /** @brief 전역 변수 저장 폴더 이름입니다. */
        inline constexpr const utf8* kGlobalVarsFolder = "globalvars";

        /** @brief 엔진 셸 기동 XML 입니다(Content 기준 상대 경로). */
        inline constexpr const utf8* kEngineDefaultAssets = "engine/data/enginedefaultassets.xml";
        /** @brief 팩 상대 게임 설정 파일입니다(`GameSettings`). 게임마다 이 이름 하나다. */
        inline constexpr const utf8* kGameSettingsFile = "data/gamesettings.xml";
        /** @brief 에셋 메타 파일 확장자입니다. */
    } // namespace constant::path
} // namespace sw
