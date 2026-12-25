#include "pch.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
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
        sceneServices._pAssetManager      = engine::findSubsystem<AssetManager>();
        sceneServices._pDefaultAssets     = engine::findSubsystem<EngineDefaultAssets>();
        sceneServices._pTaskManager       = engine::findSubsystem<TaskSubsystem>();
        sceneServices._pTypeRegistry      = engine::findSubsystem<TypeRegistry>();
        sceneServices._pTickBatchRegistry = engine::findSubsystem<TickBatchRegistrySubsystem>();
        sceneServices._pEngineSubsystems  = engine::EngineScopeUtil::getEngineSubsystems();
        sceneServices._pObjectIDAllocator = engine::findSubsystem<ObjectIDAllocatorSubsystem>();
        return sceneServices;
    }
} // namespace sw
