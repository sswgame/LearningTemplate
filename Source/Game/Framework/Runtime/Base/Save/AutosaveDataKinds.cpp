/**
 * @file AutosaveDataKinds.cpp
 * @brief 자동 저장 정책 파일(`<팩>/data/autosave.xml`)의 데이터 종류입니다. 감시 값 `Autosave.SaveCount` · `Autosave.LastCheckpoint` 는 개발 모듈(`AutosaveDataKindWatches.cpp`)이 건다.
 */
#include "pch.h"

#include "Core/Container/string.h"

#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"

#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    SW_ASSET_TYPE( AutosaveRules, AssetTypeDef::makePackData( "autosave", AssetTypeLoader::of<AutosaveRules>() ) );
} // namespace sw
