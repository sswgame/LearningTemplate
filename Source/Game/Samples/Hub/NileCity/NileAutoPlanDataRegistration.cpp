#include "pch.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Game/Samples/Hub/NileCity/NileCityPlanner.h"

namespace sw
{
    /** @brief 나일 도시 미니게임 자동 계획(`NileAutoPlanStepDef` 의 원소 목록)의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 파일을 알아본다). */
    SW_ASSET_TYPE( NileAutoPlan,
                   AssetTypeDesc::makePackData( "autoplan", AssetTypeLoader::with<vector<NileCityPlanner::AutoPlanStep>, &NileCityPlanner::readPlanFile>( MemoryTag::Game ) ) );
} // namespace sw
