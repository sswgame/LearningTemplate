/**
 * @file EditorNetProfilerHistory.h
 * @brief Multiplayer 창 Profiler 탭의 시계열과 메시지 종류별 비중 계산입니다. ImGui 에 의존하지 않습니다.
 * @details 자식 프로세스마다 `net.stats` 를 0.5 초 간격으로 묻고, 응답(`NetStatsReport`)이 올 때마다 표본 하나를 링 버퍼에 넣는다.
 *          누적 값(패킷 수, 재전송)은 앞 보고와의 차이를 시간으로 나눠 초당 값으로 바꾸고, 대역폭과 RTT, 손실은 보고 값을 그대로 쓴다.
 *          프레임에 수집 비용을 더하지 않는다. 자식은 이미 세고 있는 연결 통계와 라우터 집계를 한 줄로 옮길 뿐이고, 묻는 일은 탭이 보일 때와
 *          `netplay.profile` 동안만 한다. 언리얼의 Network Insights, 유니티의 Netcode Runtime Stats Monitor 에 해당한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetProfilerSample.h"

#include "Foundation/Network/Message/NetStatsReport.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class EditorNetPlaySessionSubsystem;

    /**
     * @class EditorNetProfilerHistory
     * @brief 멀티 프로세스 재생 세션의 프로세스마다 시계열을 듭니다. 게임(UI) 스레드에서만 씁니다.
     * @details 세션이 새로 서면(세션 번호가 바뀌면) 지운다. 세션이 멈추면 마지막 시계열을 그대로 둔다(멈춘 뒤에도 본다).
     */
    REFLECT( DevReflect )
    class EditorNetProfilerHistory
    {
    public:
        /** @brief 프로세스 하나의 시계열과 마지막 보고입니다. */
        struct Track
        {
            /**
             * @class Series
             * @brief 표본을 정해진 수만큼 보관하는 링 버퍼(`RingBuffer`)와 그 채널 읽기입니다. 가득 차면 가장 오래된 표본을 덮어씁니다.
             */
            class Series
            {
            public:
                /** @brief 용량입니다. 0.5 초 간격이면 2 분 남짓입니다(`RingBuffer` 는 2 의 거듭제곱만 받는다). */
                static constexpr uint32 kCapacity = 256;

                void push( const EditorNetProfilerSample& sample ) { _ring.push( sample ); }

                int32 getCount() const { return static_cast<int32>( _ring.size() ); }
                /** @brief 가장 최근 표본입니다. 비었으면 nullptr 입니다. */
                const EditorNetProfilerSample* findLatest() const;
                /** @brief 한 필드의 값을 오래된 것부터 @p outListValue 에 다시 씁니다. 그래프를 그릴 때 씁니다. */
                void copyChannel( EditorNetProfilerChannel channel, vector<float32>& outListValue ) const;
                /** @brief 한 필드의 가장 큰 값입니다. 비었으면 0 입니다. */
                float32 computePeak( EditorNetProfilerChannel channel ) const;

            private:
                RingBuffer<EditorNetProfilerSample, kCapacity> _ring;
            };

            Series                       _series{};
            NetStatsReport               _lastReport{};
            vector<EditorNetReplicaRate> _listReplicaRate{}; ///< 마지막 두 보고의 복제 셈 차(앞 보고가 없으면 비어 있다)
            MonotonicNanoseconds         _lastTime{};
            uint32                       _seenReportCount{ 0 }; ///< 세션이 받은 보고 수 가운데 이미 넣은 것(`EditorNetPlayProcessStatus::_statsReportCount`)
            bool                         _bHasReport{ false };
        };

        REFLECT_BODY( DevReflect );
        EditorNetProfilerHistory();

        /** @brief 간격이 지났으면 돌고 있는 프로세스마다 `net.stats` 를 묻고, 세션에 새로 온 보고를 표본으로 넣습니다. */
        void update( EditorNetPlaySessionSubsystem& session, MonotonicNanoseconds now );
        void clear();

        int32        getTrackCount() const { return static_cast<int32>( _listTrack.size() ); }
        const Track* findTrack( int32 processIndex ) const;
        /** @brief 모든 프로세스의 표본 수 합입니다(감시 값 `Editor.NetPlayProfilerSamples`). */
        int32 computeSampleCount() const;
        /** @brief 모든 프로세스 가운데 한 필드의 가장 큰 값입니다. */
        float32 computePeak( EditorNetProfilerChannel channel ) const;
        /** @brief 모든 프로세스의 마지막 보고에서 한 방향(받은 · 보낸)의 종류별 셈을 @p outListEntry 뒤에 붙입니다(`computeTypeShares` 의 입력). */
        void collectTypeEntries( NetFlowDirection direction, vector<NetStatsTypeEntry>& outListEntry ) const;

    private:
        /** @brief 세션 번호(`EditorNetPlaySessionSubsystem::getSessionSerial`)가 맞춰 둔 것과 다르면 시계열을 지우고 그 세션에 맞춥니다. */
        FUNCTION( TestCallable )
        void followSession( uint32 sessionSerial );
        /** @brief 프로세스 @p processIndex 의 보고 하나를 표본으로 넣습니다. 그 프로세스의 슬롯이 없으면 늘립니다. */
        FUNCTION( TestCallable )
        void ingest( int32 processIndex, const NetStatsReport& report, MonotonicNanoseconds time );

    private:
        vector<Track>        _listTrack;
        MonotonicNanoseconds _lastQuery;
        uint32               _sessionSerial; ///< `_listTrack` 이 맞춰진 세션의 번호(포트는 고정 프리셋이면 세션마다 같다)
        uint8                _bQueried : 1;  ///< 이 세션에 한 번이라도 물었다
    };
} // namespace sw::editor
