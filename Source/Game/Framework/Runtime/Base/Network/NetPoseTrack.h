/**
 * @file NetPoseTrack.h
 * @brief 호스트가 간격을 두고 보내는 판에 든 여러 몸의 자세를 월드 서버 시계 위에서 이어 그립니다.
 * @details 받은 자리에 그대로 놓으면 몸이 보내는 간격만큼 서 있다가 한 프레임에 뛴다. 표본 두 간격 뒤의 시각을 그리고(`NetRenderClock`) 그 앞뒤 표본을 잇는다(`InterpolationBuffer`).
 *          몸은 칸 번호로 가른다. 바로 앞 표본에 없던 몸(다시 보이게 된 사람)과 낼 수 없는 거리를 옮긴 몸(순간이동)은 잇지 않는다. 규칙 상태는 부르는 쪽이 받은 그대로 두고 그리는 자리만 여기서 얻는다.
 *          유니티 NGO `NetworkTransform` 의 보간 · 순간이동 문턱에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Network/Replication/InterpolationBuffer.h"
#include "Foundation/Network/Replication/NetClock.h"

namespace sw
{
    class Duration;

    /**
     * @class NetPoseTrack
     * @brief 칸마다의 받은 자세 표본과, 모든 칸이 함께 쓰는 그리는 시각입니다(파일 머리말 참고).
     * @code
     *     if ( track.beginSample( snapshot._serverTick, sendInterval ) )
     *         track.observe( slot, position, yaw, moveSpeed ); // 이 표본에 있는 몸마다
     *     track.follow( link.getServerClock() );               // 프레임에 한 번
     *     const optional<NetPoseTrack::TrackPose> pose = track.findPose( slot );
     * @endcode
     */
    class SW_GAME_API NetPoseTrack
    {
    public:
        /** @brief 몸 하나의 자세입니다. 자리의 기준(월드 · 배 로컬)은 부르는 쪽이 정합니다. */
        struct TrackPose
        {
            float3  _position{};
            float32 _yaw{ 0.0f };    ///< 라디안
            uint32  _jumpCount{ 0 }; ///< 순간이동마다 올린다. 값이 다른 표본 사이는 잇지 않는다
        };

        NetPoseTrack();

        /** @brief 표본과 그리는 시각을 비웁니다(새 판, 규칙을 이쪽이 돌리게 됨). */
        void clear();
        /**
         * @brief 서버 틱 @p serverTick 의 표본을 엽니다. 틱이 줄었으면 새 월드라 앞의 것을 비우고 받습니다.
         * @return 이미 받은 틱이면 false 입니다 — `observe` 를 부르지 않는다(마지막 판을 프레임마다 다시 넣는 쪽이 있다).
         */
        [[nodiscard]] bool beginSample( uint32 serverTick, Duration sampleInterval );
        /** @brief 지금 연 표본에 칸 @p slot 의 자세를 넣습니다. @p moveSpeed(초당)로 갈 수 있는 거리의 두 배를 넘게 옮겼으면 순간이동으로 봅니다. */
        void observe( size_t slot, const float3& position, float32 yaw, float32 moveSpeed );
        /** @brief 새 표본의 틱을 월드의 서버 시계 @p clock 에 한 번 알리고 그리는 시각을 맞춥니다. 프레임에 한 번입니다. */
        void follow( NetClock& clock );

        /** @brief 칸 @p slot 의 지금 그릴 자세입니다. 표본이 없으면 없음입니다(판을 스스로 돌리는 쪽은 늘 없음). */
        optional<TrackPose> findPose( size_t slot ) const;
        /** @brief 마지막 표본 뒤 서버 시계가 흐른 시간(초)입니다. 표본이 없으면 0 입니다. 궤적이 정해진 것(포탄)을 받은 시각에서 이어 그릴 때 씁니다. */
        float32 getSecondsSinceSample() const { return _secondsSinceSample; }

    private:
        struct Slot
        {
            InterpolationBuffer<TrackPose> _buffer{};
            TrackPose                      _newest{};
            uint32                         _newestTick{ 0 };
        };

        vector<Slot>   _listSlot;
        NetRenderClock _renderClock;
        uint32         _previousTick; ///< 지금 연 표본 바로 앞 표본의 틱
        float32        _secondsSinceSample;
        uint8          _bTickPending : 1; ///< 연 표본의 틱을 아직 시계에 알리지 않았다. 알린 틱을 다시 넣으면 새 월드에서 되감은 시계를 옛 틱으로 끌어올린다
    };
} // namespace sw
