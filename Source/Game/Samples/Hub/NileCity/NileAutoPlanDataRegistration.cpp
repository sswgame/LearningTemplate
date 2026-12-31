#include "pch.h"

#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Samples/Hub/NileCity/NileCityPlanner.h"

namespace sw
{
    /** @brief 나일 도시 미니게임 자동 계획(`NileAutoPlanStepDef` 의 원소 목록)의 데이터 파일 종류와 그 공유 캐시입니다(스키마 테스트가 이 줄로 파일을 알아본다). */
    SW_MODULE_SHARED_ASSET_CACHE( NileAutoPlan, NileAutoPlan, , NileAutoPlan::kAssetType.withLoader( AssetTypeLoader::of<NileAutoPlan>( MemoryTag::Game ) ) );
} // namespace sw
