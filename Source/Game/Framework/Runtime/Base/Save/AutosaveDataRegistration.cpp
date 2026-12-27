/**
 * @file AutosaveDataRegistration.cpp
 * @brief 자동 저장 정책 파일(`*.autosave.xml`)의 데이터 종류입니다. 감시 값 `Autosave.SaveCount` · `Autosave.LastCheckpoint` 는 개발 모듈(`AutosaveControllerWatches.cpp`)이 건다.
 */
#include "pch.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"

namespace sw
{
    SW_ASSET_TYPE( AutosaveRules, AssetTypeDesc::makePackData( "autosave", AssetTypeLoader::of<AutosaveRules>() ) );
} // namespace sw
