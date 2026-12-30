/**
 * @file ScopedSequenceHistory.h
 * @brief 컷씬 재생기가 알린 기록을 플레이어마다 종류별로 세는 가드입니다(Tests 폴더라 배포에 없다).
 * @details 사는 동안 `EngineDevTable::_sequencePlayback` 에 걸린 개발 구현을 떼고 자신을 겁니다. 재생하기 전에 만듭니다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/Gameplay/Sequencer/ISequencePlaybackListener.h"

namespace sw::test
{
    class ScopedSequenceHistory final : public ISequencePlaybackListener
    {
    public:
        ScopedSequenceHistory()
            : _listEntry{}
            , _suspension{ EngineDevTable::s_table._sequencePlayback }
            , _autoRegister{ this }
        {
        }
        ScopedSequenceHistory( const ScopedSequenceHistory& )            = delete;
        ScopedSequenceHistory& operator=( const ScopedSequenceHistory& ) = delete;

        /** @brief @p player 가 알린 기록 가운데 종류가 @p type 인 수입니다. */
        uint32 countOfType( const SequencePlayerComponent& player, SequenceHistoryType type ) const
        {
            uint32 typeCount = 0;
            for ( const Entry& entry : _listEntry )
            {
                typeCount += entry._pPlayer == &player && entry._type == type ? 1u : 0u;
            }
            return typeCount;
        }

        void onPlaybackRecorded( const SequencePlayerComponent& player, SequenceHistoryType type, int32 /*frame*/, uint32 /*bindingID*/, string_view /*name*/, uint8 /*detail*/ ) override { _listEntry.push_back( Entry{ &player, type } ); }
        void onCameraSignalsCollecting( bool& /*inoutbCollect*/ ) override {}
        void onPlayerDestroyed( const SequencePlayerComponent& /*player*/ ) override {}

    private:
        using Suspension   = decltype( EngineDevTable::_sequencePlayback )::Suspension;
        using AutoRegister = EngineDevRegistration<&EngineDevTable::_sequencePlayback>::AutoRegister;

        struct Entry
        {
            const SequencePlayerComponent* _pPlayer;
            SequenceHistoryType            _type;
        };

        vector<Entry>                                                                 _listEntry;
        const Suspension _suspension;
        const AutoRegister _autoRegister; ///< 맨 끝이라 먼저 풀린다
    };
} // namespace sw::test
