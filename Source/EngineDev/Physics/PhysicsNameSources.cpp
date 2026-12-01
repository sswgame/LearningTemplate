/**
 * @file PhysicsNameSources.cpp
 * @brief 물리 설정(`physicssettings.xml`)의 이름 표 셋(충돌 프로필 · 충돌 채널 · 물리 재질)을 이름 칸 출처(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 표는 초기화된 `PhysicsSubsystem` 의 설정이고, 없으면(도구 · 서비스 없는 테스트) `PhysicsSubsystem::kSettingsPath` 를 한 번 읽은 것이다. 한 번 읽은 표는 프로세스가 끝날 때까지 그대로다.
 */
#include "pch.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Physics/PhysicsSettings.h"
#include "Engine/Physics/PhysicsSubsystem.h"

#include "EngineDev/Reflection/PropertyNameSource.h"

namespace sw
{
    namespace
    {
        struct PhysicsNameSourceInternal
        {
            /** @brief 물리 설정 파일을 읽습니다. 못 읽으면 단언하고 빈 표다. 기본 표를 지어내지 않으므로 모든 이름이 "표에 없음" 오류로 드러난다. */
            static PhysicsSettings loadSettingsFromFile()
            {
                PhysicsSettings settings;
                const bool      bLoaded = settings.loadFromAsset( AssetID{ PhysicsSubsystem::kSettingsPath } );
                SW_LOG_ASSERT( bLoaded, "Physics settings '%#' could not be loaded for name validation", PhysicsSubsystem::kSettingsPath );
                if ( bLoaded == false )
                    settings = PhysicsSettings{};
                return settings;
            }

            /** @brief 런타임이 쓰는 물리 표입니다. 초기화된 `PhysicsSubsystem` 이 있으면 그것, 없으면 파일을 한 번(스레드 안전하게) 읽은 것이다. */
            static const PhysicsSettings& getSettings()
            {
                const PhysicsSubsystem* pSystem = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<PhysicsSubsystem>() : nullptr;
                if ( pSystem != nullptr && pSystem->isInitialized() )
                    return pSystem->getSettings();
                static const PhysicsSettings s_settingsFromFile = loadSettingsFromFile();
                return s_settingsFromFile;
            }

            /** @brief 프로필 표입니다. 런타임 레이어 번호(`PhysicsSettings::findLayerIndex`)가 닿는 앞 `kMaxLayerCount` 개만 낸다. */
            static void collectProfileNames( vector<hashed_string>& outListName )
            {
                outListName.clear();
                const vector<CollisionProfileDef>& listProfile = getSettings()._listProfile;
                for ( size_t index = 0; index < listProfile.size() && index < PhysicsSettings::kMaxLayerCount; ++index )
                {
                    outListName.push_back( listProfile[index]._name );
                }
            }

            static void collectChannelNames( vector<hashed_string>& outListName )
            {
                outListName.clear();
                for ( const CollisionChannelDef& channel : getSettings()._listChannel )
                {
                    outListName.push_back( channel._name );
                }
            }

            static void collectMaterialNames( vector<hashed_string>& outListName )
            {
                outListName.clear();
                for ( const PhysicsMaterialDef& material : getSettings()._listMaterial )
                {
                    outListName.push_back( material._name );
                }
            }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, CollisionProfile, "CollisionProfile",
                        "collision profiles (physicssettings.xml)", "layer 0 is used", &::sw::PhysicsNameSourceInternal::collectProfileNames );
SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, CollisionChannel, "CollisionChannel",
                        "collision channels (physicssettings.xml)", "the channel is ignored", &::sw::PhysicsNameSourceInternal::collectChannelNames );
SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, PhysicsMaterial, "PhysicsMaterial",
                        "physics materials (physicssettings.xml)", "the first material is used", &::sw::PhysicsNameSourceInternal::collectMaterialNames );
