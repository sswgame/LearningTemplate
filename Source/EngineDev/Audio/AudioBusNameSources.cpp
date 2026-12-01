/**
 * @file AudioBusNameSources.cpp
 * @brief 기본 믹서 그래프(`AudioSubsystem::kDefaultMixerPath`)의 버스 이름을 이름 칸 출처 `AudioBus`(`PropertyNameSource`)로 올립니다. 개발 전용 소스다.
 * @details 이벤트 · 음악 정의의 버스 칸이 가리키는 표다. 런타임도 게임 믹서(기본 그래프)에서 버스를 찾는다(`AudioEngine::resolveBusIndex`).
 *          Godot 의 `AudioStreamPlayer.bus` 가 버스 레이아웃의 이름을 고르기 목록으로 주는 것과 같은 자리다. 표는 파일을 한 번 읽은 것이고 프로세스가 끝날 때까지 그대로다.
 */
#include "pch.h"

#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Audio/AudioSubsystem.h"

#include "EngineDev/Reflection/PropertyNameSource.h"

namespace sw
{
    namespace
    {
        struct AudioBusNameSourceInternal
        {
            /** @brief 기본 믹서 그래프를 읽습니다. 못 읽으면 단언하고 빈 표다. 기본 표를 지어내지 않으므로 모든 이름이 "표에 없음" 오류로 드러난다. */
            static AudioMixerDef loadMixerFromFile()
            {
                AudioMixerDef mixer;
                const bool    bLoaded = mixer.loadFromAsset( AssetID{ AudioSubsystem::kDefaultMixerPath } );
                SW_LOG_ASSERT( bLoaded, "Audio mixer graph '%#' could not be loaded for name validation", AudioSubsystem::kDefaultMixerPath );
                if ( bLoaded == false )
                    mixer = AudioMixerDef{};
                return mixer;
            }

            static void collectBusNames( vector<hashed_string>& outListName )
            {
                static const AudioMixerDef s_mixerFromFile = loadMixerFromFile();
                outListName.clear();
                for ( const AudioBusDef& bus : s_mixerFromFile._listBus )
                {
                    outListName.push_back( bus._name );
                }
            }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, AudioBus, "AudioBus", "audio buses (default.audiomixer.xml)",
                        "the sound does not play", &::sw::AudioBusNameSourceInternal::collectBusNames );
