/**
 * @file ChannelLogic.h
 * @brief 채널 좌석 · 대기열 · 비우기의 메모리 로직과 운영자 조치 판정입니다. `ChannelLogic` 은 저장소를 읽지 않으며, 제재 · 조건 판정은 부르는 쪽(`ServerDirectoryService`)이 한 뒤 부릅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ChannelSettings.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ILiveEventQuery;
    class IStaffDirectory;

    /** @brief 계정 하나의 채널 이동입니다. 0 은 채널 밖입니다. */
    struct ChannelMove
    {
        AccountID _accountID{ 0 };
        uint32    _from{ 0 };
        uint32    _to{ 0 };
    };

    /** @brief 계정 하나가 대기열에 섰거나(`Queued`) 빠진 일입니다. 빠진 까닭은 앉음 · 떠남이면 `Ok`, 서버가 버렸으면 `QueueTimedOut` · `Closed` 입니다. */
    struct ChannelQueueChange
    {
        AccountID     _accountID{ 0 };
        ChannelResult _result{ ChannelResult::Ok };
    };

    /**
     * @class ChannelLogic
     * @brief 채널 로직입니다. 서비스 스레드 하나에서 씁니다. 이동은 `takeMoves`, 대기의 바뀜은 `takeQueueChanges` 로 거둡니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API ChannelLogic final
    {
    public:
        /** @brief 계정 하나가 앉은 자리입니다. */
        struct Seat
        {
            AccountID _accountID{ 0 };
            uint32    _number{ 0 };
        };

        REFLECT_BODY( DevReflect );
        ChannelLogic();

        /** @brief 설정을 검사해 받습니다. 번호 중복 · 빠진 값은 오류입니다(채널이 없으면 꺼진 채 성공). */
        [[nodiscard]] expected<void> initialize( const ChannelSettings& policy );

        /** @brief @p listMember(파티는 함께)를 채널 @p number 로 옮깁니다. 모두 앉지 못하면 함께 대기열에 섭니다. */
        ChannelResult enter( const vector<AccountID>& listMember, uint32 number, UnixMilliseconds now );
        /** @brief 좌석과 대기를 모두 내놓습니다. */
        void leave( AccountID accountID );
        /** @brief 채널에서 내보내고 `_kickBanDuration` 동안 다시 못 들어오게 합니다. */
        void kick( AccountID accountID, UnixMilliseconds now );
        /**
         * @brief 점검 창에 맞춰 채널을 닫고 엽니다. 닫으면 사람을 가장 한산한 열린 채널로 옮기고(자리가 없으면 밖으로), 그 채널의 대기를 버립니다.
         * @details 옮겨 받는 채널은 입장 검사를 지나지 않으므로 입장 조건(`_requiredStat`)이 있는 채널과 그 계정이 추방당한 채널은 고르지 않는다.
         */
        void setClosed( uint32 number, bool bClosed, UnixMilliseconds now );
        /** @brief 시한이 지난 대기를 버리고 자리가 난 채널의 대기열 앞부터 앉힙니다. 당겨진 순번은 `_queueReportInterval` 마다 모아 알립니다. */
        void update( UnixMilliseconds now );
        void takeMoves( vector<ChannelMove>& outListMove );
        void takeQueueChanges( vector<ChannelQueueChange>& outListChange ) { _waitingLines.takeChanges( outListChange ); }

        const ChannelSettings& getPolicy() const { return _policy; }
        const ChannelDef*      findDef( uint32 number ) const;
        uint32                 getChannelOf( AccountID accountID ) const;
        /** @brief @p result 에 계정의 지금 자리와 대기를 채운 본문입니다. 응답과 알림은 모두 이것으로 만듭니다. */
        ChannelReply makeReply( AccountID accountID, ChannelResult result ) const;
        /** @brief 계정이 앉았거나 대기 중이면 그 상태입니다(결과는 대기면 `Queued`, 아니면 `Ok`). 채널 밖이면 비어 있습니다. */
        optional<ChannelReply> findSeat( AccountID accountID ) const;
        bool                   isKicked( AccountID accountID, uint32 number, UnixMilliseconds now ) const;
        /** @brief 채널 @p number 의 지금 경험치 배율입니다. 채널이 아니면 기본 100 이고, 채널의 이벤트가 열려 있으면 이벤트 배율을 곱합니다. */
        int32 computeExperiencePercent( uint32 number, AccountID accountID, UnixMilliseconds now, const ILiveEventQuery* pEvents ) const;
        /** @brief 채널이 꺼져 있으면 true(제한 없음), 켜져 있으면 둘이 같은 PK 채널에 앉아 있을 때만 true 입니다. */
        bool isPlayerKillAllowed( AccountID attackerID, AccountID victimID ) const;
        /**
         * @brief 저장소를 읽기 전의 운영자 조치 검사입니다. 둘 다 그 채널에 앉아 있어야 하고(NotInChannel), 자기 자신 · 모르는 조치 · 상한 밖 채팅 금지 시간은 NotAllowed 입니다.
         * @details 운영자 지정 · 대상 등급은 `ChannelModeration` 이 저장소에서 본다.
         */
        ChannelResult evaluateModeration( AccountID instigatorID, const ChannelModerateRequest& request ) const;
        /**
         * @brief 입장 금지를 다시 읽을 자리를 @p maxCount 개까지 꺼냅니다. `_sanctionRecheck` 마다 앉은 전원이 한 번씩 나오고, 이번 회차가 끝났으면 비어 있습니다.
         * @details 전원을 저장 일 하나로 읽으면 사람 수만큼 저장소 스레드를 막아 다른 서비스의 쓰기가 함께 늦는다. 부르는 쪽은 앞 묶음의 답을 받은 뒤 다음을 꺼낸다.
         */
        void takeRecheckSeats( UnixMilliseconds now, size_t maxCount, vector<Seat>& outListSeat );
        /** @brief @p seat 에 아직 앉아 있을 때만 내보냅니다. 제재를 읽는 사이 다른 채널로 옮긴 계정은 그 채널의 입장 검사를 이미 지났습니다. */
        void leaveSeat( const Seat& seat );
        void makeEntries( vector<ChannelEntry>& outListEntry ) const;

    private:
        /** @brief 함께 앉기를 기다리는 묶음입니다. */
        struct Waiting
        {
            vector<AccountID> _listMember{};
            UnixMilliseconds  _since{};
            int32             _reportedPosition{ 0 }; ///< 멤버에게 마지막으로 알린 순번(1 부터)
        };

        /**
         * @class WaitingLineTable
         * @brief 채널마다 하나인 대기열과, 계정이 선 대기열의 색인입니다. 줄 번호는 `_policy._listChannel` 의 순서입니다.
         * @details 줄 · 사람 수 · 색인을 함께 고친다. 따로 들면 한쪽만 고친 자리가 없는 줄을 가리킨다. 계정은 한 줄에만 선다.
         *          서고 빠질 때마다 바뀜을 스스로 남긴다. 고치는 쪽이 따로 남기면 빠뜨린 길에서 클라이언트가 낡은 대기를 보인다.
         */
        class WaitingLineTable
        {
        public:
            WaitingLineTable();

            /** @brief 모두 비우고 줄 @p lineCount 개로 다시 섭니다. */
            void reset( size_t lineCount );
            /** @brief 묶음 @p listMember 를 줄 @p lineIndex 의 끝에 세웁니다. 다른 줄에 선 멤버는 먼저 뺍니다. */
            void push( size_t lineIndex, const vector<AccountID>& listMember, UnixMilliseconds since );
            /** @brief 옮기거나 떠나는 계정 하나를 선 줄에서 뺍니다. 남은 멤버는 자리를 지키고, 빈 묶음은 사라집니다. */
            void remove( AccountID accountID );
            /** @brief 앞 묶음 @p groupCount 개를 까닭 @p result 로 한 번에 뺍니다. */
            void removeFront( size_t lineIndex, size_t groupCount, ChannelResult result );
            /** @brief 마지막으로 알린 뒤 순번이 당겨진 묶음의 멤버마다 바뀜(`Queued`)을 남깁니다. */
            void reportMovedPositions();
            void takeChanges( vector<ChannelQueueChange>& outListChange ) { _changeBuffer.takeAll( outListChange ); }

            /** @brief 줄 @p lineIndex 의 묶음들입니다. 앞이 먼저 선 것이다. */
            const vector<Waiting>& getGroups( size_t lineIndex ) const { return _listLine[lineIndex]._listGroup; }
            int32                  getMemberCount( size_t lineIndex ) const { return _listLine[lineIndex]._memberCount; }
            /** @brief 계정이 선 줄 번호입니다. 서지 않았으면 비어 있습니다. */
            optional<size_t> findLine( AccountID accountID ) const;

        private:
            struct Line
            {
                vector<Waiting> _listGroup{};
                int32           _memberCount{ 0 }; ///< `_listGroup` 의 사람 수다
            };

        private:
            vector<Line>                     _listLine;
            unordered_map<AccountID, size_t> _mapAccountToLine;
            EventBuffer<ChannelQueueChange>  _changeBuffer;
        };

        struct Channel
        {
            int32 _memberCount{ 0 };
            uint8 _bClosed{ SW_FALSE };
        };

        struct Kick
        {
            UnixMilliseconds _until{};
            uint32           _number{ 0 };
        };

        int32 findIndex( uint32 number ) const;
        void  move( AccountID accountID, uint32 to );
        bool  hasRoom( int32 index, const vector<AccountID>& listMember, uint32 number ) const;
        /** @brief 대기 중이면 그 채널 번호, 아니면 0 입니다. */
        FUNCTION( TestCallable )
        uint32 getQueuedChannel( AccountID accountID ) const;

    private:
        ChannelSettings                        _policy;
        vector<Channel>                        _listChannel; ///< `_policy._listChannel` 과 같은 순서
        vector<ChannelMove>                    _listMove;
        vector<AccountID>                      _listRecheck; ///< 이번 회차에 제재를 아직 다시 읽지 않은 계정이다
        unordered_map<AccountID, uint32>       _mapAccountToChannel;
        WaitingLineTable                       _waitingLines;
        unordered_map<AccountID, vector<Kick>> _mapAccountToKick;
        UnixMilliseconds                       _nextRecheck;        ///< 다음 제재 다시 읽기 회차의 시각이다
        UnixMilliseconds                       _nextPositionReport; ///< 다음에 당겨진 대기 순번을 모아 알릴 시각이다
    };

    /** @brief 채널 운영자 조치의 저장소 쪽 판정과 기록입니다. 저장소 스레드에서 부릅니다. */
    struct SW_KIT_SERVER_API ChannelModeration
    {
        /**
         * @brief 운영자 권한과 대상 등급을 같은 저장 일 안에서 보고(읽은 버전이 커밋 조건), 채팅 금지와 감사 줄을 씁니다. 거절도 감사에 남깁니다.
         * @param pStaff GM 대상 거절에 씁니다. null 이면 GM 키트가 없는 서버입니다.
         * @param outResult 조치했으면 Ok. 좌석에서 내보내는 일은 부른 쪽이 합니다.
         */
        static ServiceStoreResult apply( IServiceStoreConnection& connection, const IStaffDirectory* pStaff, AccountID instigatorID, const ChannelModerateRequest& request,
                                         UnixMilliseconds now, ChannelResult& outResult );
    };
} // namespace sw
