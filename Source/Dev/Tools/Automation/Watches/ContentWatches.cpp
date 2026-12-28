/**
 * @file ContentWatches.cpp
 * @brief 게임이 싣는 팩 데이터의 자동화 감시 값입니다 — `Content.GameDataReadable`.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    namespace
    {
        struct ContentWatchesInternal
        {
            /**
             * @brief 감시 값 `Content.GameDataReadable` 입니다. 종류 `target` · 소유 `key` 의 줄이 게임의 팩 목록(붙은 DLC 포함)에 있고 그 에셋이 읽히면 1, 아니면 0 입니다.
             * @details 경로가 아니라 종류와 소유로 묻는다 — 본편 시나리오가 DLC 의 에셋 경로를 적으면 본편이 DLC 를 가리키는 참조가 된다.
             */
            [[nodiscard]] static bool tryGetGameDataReadable( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const expected<string> assetID = ContentPackManifest::resolveType( constant::path::kGamePack, query._target, query._key );
                string                 text;
                const bool             bReadable = assetID.has_value() && XMLReadUtil::readText( AssetID{ *assetID }, text ); // 팩의 카탈로그는 이진 쿠킹본이다
                outValue.setNumber( bReadable ? 1.0 : 0.0 );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( contentGameDataReadable, "Content.GameDataReadable", "1 while the game's packs (mounted DLC included) list data kind target for owner key and its asset can be read",
                               &ContentWatchesInternal::tryGetGameDataReadable, true, true, Simulation );
} // namespace sw
