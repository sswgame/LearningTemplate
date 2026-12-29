/**
 * @file SceneAudioSubsystemTestAccess.h
 * @brief 테스트가 `SceneAudioSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/Audio/Spatial/AudioSpatializer.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SceneAudioSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SceneAudioSubsystemTestAccess @brief `SceneAudioSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneAudioSubsystemTestAccess
    {
        static constexpr const utf8* kUpdateScene = "updateScene";

        static constexpr const utf8* kEngineOverrideField = "_pEngineOverride";
        static constexpr const utf8* kOcclusionOverrideField = "_pOcclusionOverride";

        static void setAudioEngine( SceneAudioSubsystem& self, AudioEngine* pEngine ) { test::ReflectedFieldRead::edit<AudioEngine*>( self, kEngineOverrideField ) = pEngine; }
        static void setOcclusionQuery( SceneAudioSubsystem& self, const IAudioOcclusionQuery* pQuery ) { test::ReflectedFieldRead::edit<const IAudioOcclusionQuery*>( self, kOcclusionOverrideField ) = pQuery; }
        static void update( SceneAudioSubsystem& self, float32 deltaSeconds, const CameraComponent* pCamera, const IPhysicsScene3D* pScene3D, const IPhysicsScene2D* pScene2D = nullptr ) { test::ReflectedMethod<void( float32, const CameraComponent*, const IPhysicsScene3D*, const IPhysicsScene2D* )>::call( self, kUpdateScene, deltaSeconds, pCamera, pScene3D, pScene2D ); }
    };
} // namespace sw
