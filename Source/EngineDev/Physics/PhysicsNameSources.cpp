/**
 * @file PhysicsNameSources.cpp
 * @brief 물리 설정(`physicssettings.xml`)의 이름 표 셋(충돌 프로필 · 충돌 채널 · 물리 재질)을 이름 칸 출처(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 표는 초기화된 `PhysicsSubsystem` 의 설정(다시 읽기를 따른다)이고, 그 전(물리보다 먼저 서는 단계)이나 물리를 세우지 않은 실행에서는 기동이 `PhysicsSubsystem::kSettingsPath` 를
 *          한 번 읽어 둔 것이다(`EngineStartupSettings`).
 */
#include "pch.h"

#include "Engine/Config/EngineDefaultSettings.h"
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
            /** @brief 물리 설정 파일을 읽습니다(기동이 한 번 부른다). 못 읽으면 오류를 남기고 nullptr 이라 기동이 멈춘다(기본 표를 지어내지 않는다). */
            static shared_ptr<const PhysicsSettings> loadSettingsFromFile()
            {
                shared_ptr<PhysicsSettings> pSettings = make_shared<PhysicsSettings>();
                if ( pSettings->loadFromAsset( AssetID{ PhysicsSubsystem::kSettingsPath } ) == false )
                {
                    SW_LOG_ERROR_ID( "PhysicsNameSource.SettingsUnreadable", "Physics settings '%#' could not be loaded for name validation", PhysicsSubsystem::kSettingsPath );
                    return nullptr;
                }
                return pSettings;
            }

            /** @brief 런타임이 쓰는 물리 표입니다. 초기화된 `PhysicsSubsystem` 이 있으면 그것, 없으면 기동이 읽어 둔 것이다. */
            static const PhysicsSettings& getSettings()
            {
                const PhysicsSubsystem* pSystem = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<PhysicsSubsystem>() : nullptr;
                if ( pSystem != nullptr && pSystem->isInitialized() )
                    return pSystem->getSettings();
                return EngineStartupSettings<PhysicsSettings, &PhysicsNameSourceInternal::loadSettingsFromFile>::get();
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
                        "collision profiles (physicssettings.xml)", "no body is created", ::sw::PropertyNameEmpty::Error, &::sw::PhysicsNameSourceInternal::collectProfileNames );
SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, CollisionChannel, "CollisionChannel",
                        "collision channels (physicssettings.xml)", "the channel is ignored", ::sw::PropertyNameEmpty::Error, &::sw::PhysicsNameSourceInternal::collectChannelNames );
// 빈 재질 이름은 설정의 `_defaultMaterial`(셰이프는 바디의 재질)이다.
SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, PhysicsMaterial, "PhysicsMaterial",
                        "physics materials (physicssettings.xml)", "no shape or body is created", ::sw::PropertyNameEmpty::Allowed, &::sw::PhysicsNameSourceInternal::collectMaterialNames );
