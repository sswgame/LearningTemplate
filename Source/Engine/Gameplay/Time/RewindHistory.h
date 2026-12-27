/**
 * @file RewindHistory.h
 * @brief 되감기 기록입니다: 최신 프레임 하나를 통째로 두고, 앞 프레임은 바로 뒤 프레임과 다른 바이트만 둡니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/deque.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @class RewindHistory
     * @brief 길이(시간)와 메모리(바이트) 한도가 있는 상태 바이트 기록입니다.
     * @details 차이를 뒤에서 앞으로 두므로(뒤 프레임 → 앞 프레임) 가장 오래된 것부터 버려도 남은 프레임이 그대로 읽히고, 키프레임이 없습니다.
     *          되감기는 늘 최신부터 거슬러 가므로 차이를 하나씩 풀면 됩니다.
     */
    class SW_API RewindHistory
    {
    public:
        /** @brief 한도를 정하고, 넘는 만큼 오래된 프레임을 버립니다. */
        void setLimits( Duration maxLength, size_t maxByteCount );
        /**
         * @brief 새 최신 프레임을 가져갑니다. @p gap 은 앞 프레임부터 흐른 시간입니다(첫 프레임이면 쓰지 않는다).
         * @param inoutFrame 부른 뒤에는 앞 프레임이 쓰던 버퍼입니다(내용은 뜻이 없다). 다음 프레임을 여기에 담으면 기록마다 새로 할당하지 않는다.
         */
        void record( vector<uint8>& inoutFrame, Duration gap );
        /** @brief 최신 프레임을 버리고 앞 프레임을 최신으로 만듭니다. 앞 프레임이 없으면 false 입니다. */
        [[nodiscard]] bool stepBack();
        /** @brief 버리지 않고 앞 프레임을 @p outFrame 에 풉니다. 앞 프레임이 없으면 false 입니다. */
        [[nodiscard]] bool composeOlder( vector<uint8>& outFrame ) const;
        /** @brief 최신 프레임과 그 앞 프레임의 간격입니다. 앞 프레임이 없으면 0 입니다. */
        Duration getNewestFrameInterval() const;
        /** @brief 최신 프레임입니다. 기록이 없으면 비어 있습니다. */
        const vector<uint8>& getNewest() const { return _newest; }
        /** @brief 최신에서 거슬러 갈 수 있는 시간입니다. */
        Duration getLength() const { return _length; }
        /** @brief 기록한 프레임 수입니다. */
        size_t getFrameCount() const { return _bHasNewest == SW_TRUE ? _olderList.size() + 1 : 0; }
        /** @brief 기록이 드는 바이트 수입니다. */
        size_t getByteCount() const { return _newest.size() + _olderByteCount; }
        /** @brief 모두 버립니다. */
        void clear();
        /** @brief 한도를 넘어 첫 기록을 버린 적이 있으면 true 입니다(가장 오래된 프레임이 처음이 아니다). */
        bool hasDroppedFrames() const { return _bDropped == SW_TRUE; }

    private:
        /** @brief 앞 프레임 = 뒤 프레임의 앞 `_prefix` 바이트 + `_middle` + 뒤 프레임의 끝 `_suffix` 바이트입니다. */
        struct DeltaFrame
        {
            vector<uint8> _middle;
            uint32        _prefix{ 0 };
            uint32        _suffix{ 0 };
            Duration      _gap{};
        };

        void trim();

    private:
        deque<DeltaFrame> _olderList;
        vector<uint8>     _newest;
        size_t            _olderByteCount{ 0 };
        size_t            _maxByteCount{ 0 };
        Duration          _length{};
        Duration          _maxLength{};
        uint8             _bHasNewest{ SW_FALSE };
        uint8             _bDropped{ SW_FALSE };
    };
} // namespace sw
