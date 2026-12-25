/**
 * @file AssetCookRoot.h
 * @brief 코드가 이름(리터럴 경로)으로 읽는 엔진 에셋의 등록표입니다 — 팩 쿠킹의 뿌리가 됩니다(`PackDependencySet`).
 * @details 쓰는 것만 담는 쿠킹은 참조 칸을 따라가므로, 칸이 아니라 코드 상수로 읽는 파일(`AudioSubsystem::kDefaultMixerPath` 등)은 그 길로 보이지 않는다.
 *          그 상수를 가진 기능이 자기 .cpp 에 `SW_ASSET_COOK_ROOT` 한 줄로 같은 상수를 올린다 — 경로가 상수 한 곳에만 있어 규칙이 한 벌이다.
 *          데이터 표(`EngineDefaultAssets`)로 옮기지 않은 까닭: 이 넷(믹서 · 2D 설정 · 블렌드 프리셋 · 물리 설정)은 엔진 기본 에셋 표를 읽는 그 기동 단계에서 상수 경로로 읽힌다
 *          (이름 칸 출처 `Dev/Engine/World/Physics/PhysicsNameSources.cpp` · 블렌드 프리셋 표 — `EngineStartupSettings`). 테스트 하네스의 기본 에셋 표는 비어 있어, 표의 칸으로 옮기면 하네스에서 읽을 경로가 없다.
 *          엔진 기본 에셋 표 자체(`constant::path::kEngineDefaultAssets`)도 이 등록으로 뿌리가 되고, 그 칸들이 나머지 엔진 에셋을 끌고 온다.
 *          등록은 엔진 안에만 둔다 — 팩 쿠킹은 게임 모듈을 올리기 전에 돈다. 게임 코드가 리터럴로 읽는 것은 `PackCookRules::_listAlwaysCook` 데이터에 적는다.
 *          언리얼은 코드가 쓰는 에셋을 설정의 소프트 경로(`DefaultEngine.ini`)나 Directories to Always Cook 으로 쿠커에 알린다 — 여기는 상수 곁의 등록이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

namespace sw
{
    /**
     * @struct AssetCookRoot
     * @brief 코드 뿌리(에셋 id) 하나의 등록 줄과 그 표입니다. 표는 프로세스 값이고 정적 등록자가 채웁니다. 경로는 정적 글(상수)이어야 한다.
     */
    struct SW_API AssetCookRoot
    {
        static constexpr const utf8* kEntryKind = "Asset cook root";

        string_view _assetID;

        string_view getEntryName() const { return _assetID; }
        /** @brief 등록 목록입니다(등록 순서, 이름은 경로). 정적 초기화와 쿠킹에서만 만진다. */
        static RegistrationList<const AssetCookRoot>& getEntries();

        /** @brief 등록된 뿌리를 @p outListAssetID 끝에 더합니다(등록 순서). */
        static void appendRoots( vector<string>& outListAssetID );
        /** @brief @p assetID 가 등록돼 있으면 true 입니다(테스트). */
        static bool hasRoot( string_view assetID ) { return NamedEntryRegistry<AssetCookRoot>::find( assetID ) != nullptr; }
    };

    /** @brief `SW_ASSET_COOK_ROOT` 가 두는 정적 등록자입니다(거절된 등록은 내리지 않는다). */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( AssetCookRootAutoRegister, AssetCookRoot );
} // namespace sw

/**
 * @brief 코드가 리터럴로 읽는 에셋을 팩 쿠킹 뿌리로 등록합니다(상수를 가진 기능의 .cpp, 파일 범위). @p assetID 는 그 상수입니다.
 * @code
 *     SW_ASSET_COOK_ROOT( DefaultAudioMixer, ::sw::AudioSubsystem::kDefaultMixerPath );
 * @endcode
 */
#define SW_ASSET_COOK_ROOT( id, assetID ) \
    SW_STATIC_REGISTRATION( assetCookRoot, ::sw::AssetCookRoot, ::sw::AssetCookRootAutoRegister, id, ::sw::string_view( assetID ) )
