/**
 * @file SeaShipPoseTrack.h
 * @brief 클라이언트가 받은 두 배의 자세를 월드 서버 시계 위에서 이어 그립니다.
 * @details 호스트는 자세를 0.1 초쯤마다 보낸다. 받은 자리에 그대로 놓으면 배가 여섯 프레임 서 있다가 한 프레임에 뛰어, 이동 속력을 재는 것(항적 `WaterWakeComponent`)의 세기가 스냅숏마다 튄다.
 *          표본 두 간격 뒤의 시각을 그리고(`NetRenderClock`) 그 앞뒤 표본을 잇는다(`InterpolationBuffer`). 배가 낼 수 없는 거리는 순간이동으로 보고 잇지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"

#include "Foundation/Network/Replication/InterpolationBuffer.h"
#include "Foundation/Network/Replication/NetClock.h"

namespace sw
{
    class Duration;
    struct SeaPose;

    /** @brief 그릴 배 하나의 수평 자세입니다. */
    struct SeaShipTrackPose
    {
        float3  _position{};     ///< 절대 자리(높이는 0 — 부력이 낸다)
        float32 _yaw{ 0.0f };    ///< 라디안
        uint32  _jumpCount{ 0 }; ///< 순간이동마다 올린다. 값이 다른 표본 사이는 잇지 않는다
    };

    /**
     * @class SeaShipPoseTrack
     * @brief 두 배의 받은 자세 표본과 그리는 시각입니다(파일 머리말 참고). 배 번호는 `SeaVoyageSimulation::kPlayerShip` · `kEnemyShip` 입니다.
     */
    class SW_KIT_API SeaShipPoseTrack
    {
    public:
        SeaShipPoseTrack() = default;

        /** @brief 표본과 그리는 시각을 비웁니다(새 판). */
        void clear();
        /** @brief 서버 틱 @p serverTick 의 두 배 자세를 받았습니다. 같은 틱을 다시 넣어도 됩니다. 틱이 줄었으면 새 월드라 처음부터 다시 받습니다. */
        void observe( uint32 serverTick, Duration sampleInterval, const SeaPose& player, const SeaPose& enemy );
        /** @brief 그리는 시각을 월드의 서버 시계 @p clock 에 맞춥니다. 프레임에 한 번입니다. */
        void follow( const NetClock& clock );
        /** @brief 배 @p ship 의 지금 그릴 자세입니다. 표본이 없으면 없음입니다. */
        optional<SeaShipTrackPose> findPose( int32 ship ) const;

    private:
        static constexpr int32 kShipCount = 2;

        InterpolationBuffer<SeaShipTrackPose> _arrBuffer[kShipCount]{};
        SeaShipTrackPose                      _arrNewest[kShipCount]{};
        NetRenderClock                        _renderClock{};
    };
} // namespace sw
