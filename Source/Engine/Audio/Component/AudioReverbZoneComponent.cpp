#include "pch.h"

#include "Engine/Audio/Component/AudioReverbZoneComponent.h"

#include "Core/Math/AABB.h"

#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
namespace sw
{
    AudioReverbZoneComponent::AudioReverbZoneComponent()
        : _snapshot{}
    {
    }
} // namespace sw
