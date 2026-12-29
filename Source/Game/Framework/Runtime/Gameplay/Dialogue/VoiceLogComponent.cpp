#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/VoiceLogComponent.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

namespace sw
{
    VoiceLogComponent::VoiceLogComponent( GameObject& owner )
        : Component{ owner }
        , _listPostedLine{}
        , _usedSubscription{}
    {
    }

    void VoiceLogComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::registerCompleted<&VoiceLogComponent::handleUsed>( *this ); // 상호작용이 없으면 코드 · 개발 명령만 낸다
    }

    void VoiceLogComponent::play()
    {
        ++_playCount;
        if ( _voice.empty() == false )
            (void)GameSound::play( _voice.getAssetID() );
        ISubtitleSink* const pSink = GameInstanceSubsystem::findSubsystem<ISubtitleSink>();
        if ( pSink == nullptr )
            return;
        for ( const uint32 lineID : _listPostedLine )
        {
            pSink->removeSubtitle( lineID );
        }
        _listPostedLine.clear();
        for ( const string& line : _listLine )
        {
            _listPostedLine.push_back( pSink->postSubtitle( _speaker, line, Duration::zero() ) );
        }
    }

    void VoiceLogComponent::handleUsed( const GameObject& /*user*/ )
    {
        play();
    }
} // namespace sw
