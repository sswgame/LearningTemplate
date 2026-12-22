/**
 * @file AssetIdentityProjectRules.cpp
 * @brief 정체성 규칙 파일(`AssetIdentityRules::kConfigFile`)을 설정 읽기로 읽고, 기동이 읽어 둔 이 프로젝트의 규칙을 내줍니다.
 * @details 규칙 형식과 그 쓰임(`AssetDatabase`)은 직렬화 폴더(1)에 있고, 설정 읽기(`ConfigSubsystem` · `EngineStartupSettings`)는 설정 폴더에 있다.
 *          설정이 직렬화를 include 하므로 직렬화가 설정을 include 하면 층 안 순환(린트 `layers`)이다. 그래서 `AssetDatabase.h` 의 읽기 둘만 에셋 층(2)에 둔다(언리얼 AssetRegistry 모듈이 설정을 읽고 CoreUObject 는 읽지 않는다). keep-old-name
 *          `AssetReferenceFields` 와 같은 꼴이다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

namespace sw
{
    namespace
    {
        using AssetIdentityProjectRules = ProjectDevSettings<AssetIdentityRules>;
    } // namespace

    bool AssetIdentityRules::load( const AbsolutePath& projectRoot )
    {
        const AbsolutePath path = projectRoot.join( kConfigFile );
        AssetIdentityRules loaded;
        const ReadResult   read = ConfigSubsystem::readConfigFile( loaded, path );
        if ( read == ReadResult::Missing )
            SW_LOG_ERROR_ID( "AssetIdentityRules.ConfigMissing", "Asset identity rules %# are missing", path.str() );
        if ( read != ReadResult::Read )
            return false; // 틀린 칸은 읽기 · 검사가 이름과 함께 남겼다
        *this = std::move( loaded );
        return true;
    }

    const AssetIdentityRules& AssetIdentityRules::getProjectRules()
    {
        return AssetIdentityProjectRules::get();
    }
} // namespace sw
