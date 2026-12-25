/**
 * @file AudioBusNameSources.cpp
 * @brief 기본 믹서 그래프(`AudioSubsystem::kDefaultMixerPath`)의 버스 이름을 이름 칸 출처 `AudioBus`(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 이벤트 · 음악 정의의 버스 칸이 가리키는 표다. 런타임도 게임 믹서(기본 그래프)에서 버스를 찾는다(`AudioEngine::resolveBusIndex`).
 *          Godot 의 `AudioStreamPlayer.bus` 가 버스 레이아웃의 이름을 고르기 목록으로 주는 것과 같은 자리다. 표는 기동이 파일을 한 번 읽어 둔 것이다(`EngineStartupSettings`).
 */
#include "pch.h"

#include "Dev/Engine/Data/Reflection/PropertyNameSource.h"

#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

namespace sw
{
    namespace
    {
        struct AudioBusNameSourcesInternal
        {
            /** @brief 기본 믹서 그래프를 읽습니다(기동이 한 번 부른다). 못 읽으면 오류를 남기고 nullptr 이라 기동이 멈춘다(기본 표를 지어내지 않는다). */
            static shared_ptr<const AudioMixerDef> loadMixerFromFile()
            {
                shared_ptr<AudioMixerDef> pMixer = make_shared<AudioMixerDef>();
                if ( pMixer->loadFromAsset( AssetID{ AudioSubsystem::kDefaultMixerPath } ) == false )
                {
                    SW_LOG_ERROR_ID( "AudioBusNameSource.MixerUnreadable", "Audio mixer graph '%#' could not be loaded for name validation", AudioSubsystem::kDefaultMixerPath );
                    return nullptr;
                }
                return pMixer;
            }

            static void collectBusNames( vector<hashed_string>& outListName )
            {
                PropertyNameSource::collectDefNames( engine::getSubsystem<EngineDefaultAssetsSubsystem>().getSettings<EngineStartupSettings<AudioMixerDef, &AudioBusNameSourcesInternal::loadMixerFromFile>>()._listBus, outListName );
            }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, AudioBus, "AudioBus", "audio buses (default.audiomixer.xml)",
                        "the sound does not play", ::sw::PropertyNameEmpty::Allowed, &::sw::AudioBusNameSourcesInternal::collectBusNames ); // 빈 버스는 sfx 다(`AudioEngine::resolveBusIndex`)
