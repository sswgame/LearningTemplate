/**
 * @file AutosaveDataRegistration.cpp
 * @brief 자동 저장 정책 파일(`*.autosave.xml`)의 데이터 종류입니다. 감시 값 `Autosave.SaveCount` · `Autosave.LastCheckpoint` 는 개발 모듈(`AutosaveControllerWatches.cpp`)이 건다.
 */
#include "pch.h"

#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"

namespace sw
{
    /** 게임 인스턴스는 공유 캐시가 쥐어 둔 한 벌을 받는다(`SharedAssetCache<AutosaveRules>::acquireRetained`). */
    SW_MODULE_SHARED_ASSET_CACHE( AutosaveRules, AutosaveRules, SW_GAME_API, AutosaveRules::kAssetType.withLoader( AssetTypeLoader::of<AutosaveRules>( MemoryTag::Game ) ) );
} // namespace sw
