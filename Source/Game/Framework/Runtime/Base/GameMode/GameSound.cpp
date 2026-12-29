#include "pch.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    bool GameSound::play( const AssetID& assetID, const hashed_string& bus )
    {
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        return pPlayer != nullptr && pPlayer->play( assetID, bus, nullptr ).isValid();
    }

    bool GameSound::playMusic( const AssetID& assetID )
    {
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        return pPlayer != nullptr && pPlayer->playMusic( assetID );
    }

    bool GameSound::playAdaptiveMusic( const AssetID& assetID )
    {
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        return pPlayer != nullptr && pPlayer->playAdaptiveMusic( assetID );
    }

    void GameSound::stopMusic()
    {
        if ( ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>() )
            pPlayer->stopMusic();
    }

    void GameSound::setMusicPaused( bool bPaused )
    {
        if ( ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>() )
            pPlayer->setMusicPaused( bPaused );
    }

    optional<float32> GameSound::findMusicSeconds()
    {
        const ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        return pPlayer != nullptr ? pPlayer->findMusicSeconds() : nullopt;
    }

    bool GameSound::loadEvents( const AssetID& assetID )
    {
        // 창구가 없으면(전용 서버 — 오디오를 짓지 않는다) 할 일이 없다. 서버는 소리 파일을 읽지 않는다.
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        return pPlayer == nullptr || pPlayer->loadEvents( assetID );
    }

    void GameSound::unloadEvents( string_view path )
    {
        if ( ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>() )
            pPlayer->unloadEvents( path );
    }

    SoundPlayingID GameSound::postEvent( const hashed_string& eventName, const optional<float3>& position )
    {
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        if ( pPlayer == nullptr || eventName.empty() )
            return SoundPlayingID{};
        return pPlayer->postEvent( PostEventDesc{ eventName, position } );
    }

    void GameSound::setObjectParameter( const GameObject& object, const hashed_string& name, float32 value )
    {
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        if ( pPlayer != nullptr )
            pPlayer->setObjectParameter( object, name, value );
    }

    void GameSound::setParameter( const hashed_string& name, float32 value )
    {
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        if ( pPlayer != nullptr )
            pPlayer->setParameter( name, value );
    }

    void GameSound::stop( SoundPlayingID playingID, Duration fadeSeconds )
    {
        ISoundPlayer* pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
        if ( pPlayer != nullptr )
            pPlayer->stop( playingID, fadeSeconds );
    }

    GameSoundQueue::GameSoundQueue()
        : _listEntry{}
    {
    }

    void GameSoundQueue::queueClip( const hashed_string& path )
    {
        SW_ASSERT( path.empty() == false );
        Entry entry;
        entry._name = path;
        entry._type = Type::Clip;
        _listEntry.push_back( entry );
    }

    void GameSoundQueue::queueEvent( const hashed_string& eventName, const optional<float3>& position )
    {
        if ( eventName.empty() )
            return;
        Entry entry;
        entry._position = position;
        entry._name     = eventName;
        entry._type     = Type::Event;
        _listEntry.push_back( entry );
    }

    void GameSoundQueue::playAll()
    {
        for ( const Entry& entry : _listEntry )
        {
            switch ( entry._type )
            {
                case Type::Clip:
                {
                    (void)GameSound::play( AssetID{ entry._name.c_str() } );
                    break;
                }
                case Type::Event:
                {
                    (void)GameSound::postEvent( entry._name, entry._position );
                    break;
                }
            }
        }
        _listEntry.clear();
    }
} // namespace sw
