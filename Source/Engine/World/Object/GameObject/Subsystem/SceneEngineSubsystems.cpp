#include "pch.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    SceneEngineSubsystems SceneEngineSubsystems::makeFromBoundEngine()
    {
        SceneEngineSubsystems sceneServices{};
        sceneServices._pAssetManager      = engine::EngineScopeUtil::findSubsystem<AssetManager>();
        sceneServices._pDefaultAssets     = engine::EngineScopeUtil::findSubsystem<EngineDefaultAssets>();
        sceneServices._pTaskManager       = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>();
        sceneServices._pTypeRegistry      = engine::EngineScopeUtil::findSubsystem<TypeRegistry>();
        sceneServices._pTickBatchRegistry = engine::EngineScopeUtil::findSubsystem<TickBatchRegistrySubsystem>();
        sceneServices._pEngineSubsystems  = engine::EngineScopeUtil::getEngineSubsystems();
        sceneServices._pObjectIDAllocator = engine::EngineScopeUtil::findSubsystem<ObjectIDAllocatorSubsystem>();
        return sceneServices;
    }
} // namespace sw
