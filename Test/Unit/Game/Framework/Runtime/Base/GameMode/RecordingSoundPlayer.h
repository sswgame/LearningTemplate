/**
 * @file RecordingSoundPlayer.h
 * @brief 낸 사운드 이벤트를 적기만 하는 테스트용 소리 창구입니다. 게임 범위에 `ISoundPlayer` 로 겁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Data/Content/AssetID.h"

namespace sw
{
    /** @brief 낸 이벤트 이름과 자리를 차례로 적는 소리 창구입니다. */
    class RecordingSoundPlayer final : public ISoundPlayer
    {
    public:
        SoundPlayingID     play( const AssetID&, const hashed_string&, const GameObject* ) override { return SoundPlayingID{ ++_playCount }; }
        bool               playMusic( const AssetID& ) override { return false; }
        [[nodiscard]] bool playAdaptiveMusic( const AssetID& ) override { return false; }
        void               stopMusic() override {}
        void               setMusicPaused( bool ) override {}
        optional<float32>  findMusicSeconds() const override { return {}; }
        [[nodiscard]] bool loadEvents( const AssetID& ) override { return true; }
        void               unloadEvents( string_view ) override {}
        SoundPlayingID     postEvent( const PostEventDesc& desc ) override
        {
            if ( desc._pTarget != nullptr )
                return SoundPlayingID{};
            return record( desc._eventName, desc._position.has_value() ? desc._position->_x : 0.0f );
        }
        void           setObjectParameter( const GameObject&, const hashed_string&, float32 ) override {}
        void           setParameter( const hashed_string&, float32 ) override {}
        void           setSnapshotIntensity( const hashed_string&, float32 intensity ) override { _snapshotIntensity = intensity; }
        void           stop( SoundPlayingID playingID, Duration ) override { _listStopped.push_back( playingID ); }
        HeldEmitterID postEventHeld( const hashed_string& eventName, const float3& position, SoundPlayingID& outPlayingID ) override
        {
            outPlayingID = record( eventName, position._x );
            return HeldEmitterID{ _listPosted.size() };
        }
        void                         updateHeldEmitter( HeldEmitterID, const float3& position, const hashed_string&, float32 ) override { _lastX = position._x; }
        void                         releaseHeldEmitter( HeldEmitterID, SoundPlayingID playingID, Duration ) override { _listStopped.push_back( playingID ); }
        const vector<hashed_string>& getPosted() const { return _listPosted; }
        /** @brief `play` 를 부른 수입니다. */
        uint64 getPlayCount() const { return _playCount; }
        /** @brief 멈춘 재생 번호를 차례로 돌려줍니다. */
        const vector<SoundPlayingID>& getStopped() const { return _listStopped; }
        /** @brief 마지막으로 내거나 옮긴 소리의 자리입니다. */
        float32                      getLastX() const { return _lastX; }
        /** @brief 마지막으로 건 스냅샷 세기입니다. */
        float32 getSnapshotIntensity() const { return _snapshotIntensity; }
        /** @brief @p eventName 을 낸 수입니다. */
        int32 countPosted( const utf8* pEventName ) const
        {
            const hashed_string eventName( pEventName );
            int32               count = 0;
            for ( const hashed_string& posted : _listPosted )
            {
                count += posted == eventName ? 1 : 0;
            }
            return count;
        }

    private:
        SoundPlayingID record( const hashed_string& eventName, float32 x )
        {
            _listPosted.push_back( eventName );
            _lastX = x;
            return SoundPlayingID{ _listPosted.size() };
        }

    private:
        vector<hashed_string>  _listPosted{};
        vector<SoundPlayingID> _listStopped{};
        uint64                 _playCount{ 0 };
        float32               _lastX{ 0.0f };
        float32               _snapshotIntensity{ 0.0f };
    };
} // namespace sw
