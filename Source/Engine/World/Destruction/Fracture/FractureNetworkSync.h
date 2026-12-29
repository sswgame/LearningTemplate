/**
 * @file FractureNetworkSync.h
 * @brief 파괴 컴포넌트가 네트워크와 주고받는 것을 맡습니다. 받는 쪽의 최근 상태 해시, `driveGroup` 이 쌓은 자세 목표, 스냅샷 바이트 형식입니다.
 * @details 그룹 바디와 렌더링을 고치는 일은 `FractureBaseComponent` 가 한다. 이 클래스는 물리와 렌더링을 모르므로 엔진 없이 테스트할 수 있다.
 *          자세 목표는 어느 스레드에서든 쌓고, 게임 스레드의 물리 프레임이 한 번에 꺼내 간다(잠금 아래).
 *          구조 상태(`DestructionState`)와 사건 기록은 건드리지 않는다. 결정성은 사건 순서가 정하고, 이 클래스는 그 순서를 바꾸지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/FormatDesc.h"

namespace sw
{
    /**
     * @brief 떨어진 그룹 하나의 현재 자세입니다. 네트워크 복제가 읽습니다.
     * @details 자리는 모두 절대다 — 서버와 클라이언트의 월드 원점이 다르다(클라이언트는 자기 카메라를 따라 옮긴다). 컴포넌트가 담고 쓸 때 `WorldOrigin` 으로 옮긴다.
     */
    struct FractureGroupPose
    {
        float3     _position{}; ///< 그룹 자세의 위치다(오브젝트 원점이 있는 절대 위치).
        float3     _center{};   ///< 절대 질량 중심이다. 보간과 오차는 이 값으로 본다. 원점은 덩어리에서 멀 수 있어서 회전하면 크게 움직인다.
        quaternion _rotation{};
        uint32     _groupID{ 0 };
        float32    _volume{ 0.0f };       ///< 배율을 곱한 부피다. 덩어리(`isChunkVolume`)면 서버가 자세를 보낸다.
        uint8      _bResting{ SW_FALSE }; ///< 잠들었거나 바디를 제거했다(멈췄다).
        uint8      _bGone{ SW_FALSE };    ///< 사라졌다
        uint8      _bDriven{ SW_FALSE };  ///< 네트워크가 자세를 정한다(클라이언트의 덩어리, 키네마틱).
        uint8      _bHasBody{ SW_FALSE }; ///< 바디가 있다(충돌한다).
        uint8      _layer{ 0 };           ///< 바디의 물리 레이어다.
    };

    /**
     * @class FractureNetworkSync
     * @brief `FractureBaseComponent` 의 값 멤버입니다. 컴포넌트가 직접(비가상으로) 부릅니다.
     */
    class SW_API FractureNetworkSync
    {
    public:
        static constexpr uint32          kRecentHashCount = 64; ///< 받는 쪽이 사건마다 기록해 두는 최근 상태 해시 수다.
        static constexpr StateFormatDesc kFormat{ "SWFS" };     ///< 스냅샷 바이트의 머리(표 · 판)다.
        /** @brief 받는 스냅샷 바이트의 상한입니다. 조각 수 상한(`FractureSettings::kMaxPieceCount`)의 상태 · 자세는 이보다 한참 작다. */
        static constexpr size_t kMaxSnapshotBytes = size_t{ 4 } * 1024 * 1024;
        /** @brief 한 물리 프레임 동안 쌓아 둘 수 있는 피해 · 스냅샷 수입니다. 넘친 것은 버리고, 어긋난 상태는 해시 대조 뒤의 스냅샷이 바로잡는다. */
        static constexpr size_t kMaxPendingDamage = 1024;
        /** @brief 쌓아 둘 수 있는 자세 목표 수입니다. 목표는 그룹마다 하나라 그룹 수 상한(조각 수 상한 `FractureSettings::kMaxPieceCount`)과 같다. 넘으면 꾸민 그룹 번호다. */
        static constexpr size_t kMaxDriveTargets = 4096;
        /** @brief 사건 기록(`DestructionEventLog`)이 드는 최대 사건 수입니다. 차면 앞 절반을 버린다 — 못 받은 쪽은 해시 대조 뒤의 스냅샷이 바로잡는다. */
        static constexpr size_t kMaxLoggedEvents = 1024;

        FractureNetworkSync();

        /** @brief 사건 수 @p eventCount 에 이르렀을 때의 상태 해시를 기록합니다. 처음 기록할 때 `kRecentHashCount` 슬롯을 잡습니다. */
        void recordStateHash( uint32 eventCount, uint64 hash );
        /** @brief 기록한 최근 해시 중 사건 수 @p eventCount 의 것을 찾습니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetStateHash( uint32 eventCount, uint64& outHash ) const;

        /**
         * @brief 그룹 하나의 자세 목표를 쌓습니다. 같은 그룹의 목표가 이미 있으면 새 것으로 바꿉니다. 어느 스레드에서든 부를 수 있습니다.
         * @return 다른 그룹의 목표가 이미 `kMaxDriveTargets` 개 쌓였으면 쌓지 않고 false 입니다.
         */
        [[nodiscard]] bool queueDriveTarget( const FractureGroupPose& target );
        /** @brief 쌓인 자세 목표를 모두 꺼냅니다. 쌓인 순서 그대로입니다. */
        void takeDriveTargets( vector<FractureGroupPose>& outListTarget );

        /** @brief 구조 상태 바이트(`DestructionState::writeSnapshot`)와 떨어진 그룹 자세를 스냅샷 바이트로 씁니다. 사라진 그룹은 번호와 사라짐 비트만 씁니다. */
        static void writeSnapshot( const vector<uint8>& stateBytes, const vector<FractureGroupPose>& listPose, vector<uint8>& outBytes );
        /**
         * @brief `writeSnapshot` 이 쓴 바이트를 읽습니다. 구조 상태 바이트는 해석하지 않고 그대로 돌려줍니다(그래프에 맞는지는 부르는 쪽이 봅니다).
         * @return 머리의 표 · 판이 다르거나 · 구조 상태 바이트가 없거나 잘렸거나 · 그룹 자세가 잘렸거나 ·
         *         자세가 `kMaxDriveTargets` 개를 넘거나 · 그룹 번호가 오름차순이 아니거나 · 그룹 회전이 단위 사원수가 아니면(`MathUtil::kCoarseEpsilon`) `Invalid` 입니다.
         *         어느 부분에서 졌는지는 @p outStateBytes 가 말한다: 비었으면 머리 · 상태 바이트, 남았으면 자세다(그때 @p outListPose 는 비운다).
         */
        [[nodiscard]] static ReadResult readSnapshot( const vector<uint8>& bytes, vector<uint8>& outStateBytes, vector<FractureGroupPose>& outListPose );

    private:
        mutable mutex                                     _driveMutex;
        vector<FractureGroupPose> _listPendingDriveTarget SW_GUARDED_BY( _driveMutex ); ///< `queueDriveTarget` 이 쌓은 목표다(그룹마다 마지막 것, 쌓인 순서).
        /// 그룹 번호 → `_listPendingDriveTarget` 의 자리. 같은 그룹을 찾으려고 쌓인 것을 훑으면 그룹 4096 개의 스냅샷 하나가 800 만 번을 견준다(쌓기마다 선형).
        unordered_map<uint32, uint32> _mapPendingDriveSlot SW_GUARDED_BY( _driveMutex );
        KeyedRingBuffer<uint64>                            _listRecentHash; ///< 사건 수로 찾는 최근 상태 해시다. 받는 쪽만 쓰므로 처음 기록할 때 슬롯을 잡는다.
    };
} // namespace sw
