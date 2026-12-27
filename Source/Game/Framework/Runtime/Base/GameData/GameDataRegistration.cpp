#include "pch.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/System/Config/Network/NetEmulationPresetTable.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"

namespace sw
{
    namespace
    {
        [[nodiscard]] bool loadGameSettings( const AssetID& id, GameSettings& outSettings )
        {
            // 입력 맵 묶음도 이 파일의 내용이다 — 카탈로그 편집기의 검사가 겹침을 함께 잡는다.
            return outSettings.loadFromAsset( id ) && InputMapSourceList::validateSettings( id );
        }
    } // namespace

    /** @brief `GameSettings` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_ASSET_TYPE( GameSettings, AssetTypeDesc::makePackData( constant::path::kGameSettingsType, AssetTypeLoader::with<GameSettings, &loadGameSettings>() ) );

    /**
     * @brief 회선 흉내 프리셋 표(`NetEmulationPresetTable`)의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 표를 읽어 본다).
     * @details 표의 형식은 Engine(Config 층)이 갖고, 등록은 표를 쓰는 게임 세션 쪽에 둔다 — Config 층은 Resource 층을 include 하지 않는다.
     */
    SW_ASSET_TYPE( NetEmulationPresets, AssetTypeDesc::makeDataFile( "netemulationpresets", AssetPathRule{ "engine/", {}, ".presets.xml" }, AssetTypeLoader::of<NetEmulationPresetTable>() ) );
} // namespace sw
