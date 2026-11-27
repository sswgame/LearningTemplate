#include "pch.h"

#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"
#include "Engine/Reflection/TypeRegistry.h"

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
        sceneServices._pEngineSubsystems  = engine::getEngineSubsystems();
        sceneServices._pObjectIDAllocator = engine::findSubsystem<ObjectIDAllocatorSubsystem>();
        return sceneServices;
    }
} // namespace sw
