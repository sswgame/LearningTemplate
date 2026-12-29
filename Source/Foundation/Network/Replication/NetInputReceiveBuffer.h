/**
 * @file NetInputReceiveBuffer.h
 * @brief 비신뢰 입력 번들을 주고받는 두 클래스를 제공합니다.
 * @details 보내는 쪽(`NetInputSendWindow`)은 상대가 확인한 다음 틱부터 가장 새 틱까지를 싣는다.
 *          받는 쪽(`NetInputReceiveBuffer`)은 틱별로 모아 두고 "빈틈없이 받은 다음 틱"을 확인으로 돌려준다.
 *          권위 서버 입력과 롤백 입력이 함께 쓴다.
 *
 *          확인에 기반하므로 연속 손실이 몇 틱이든 빈틈이 남지 않는다.
 *          "최근 N개"만 겹쳐 보내면 N을 넘는 연속 손실이 영구 빈틈이 되기 때문이다(롤백은 30틱 동안 끊기면 양쪽이 멈췄다).
 *          확인 값은 받는 쪽이 자기 메시지(스냅샷, 롤백 입력)에 실어 돌려준다. 이 클래스는 값만 제공한다.
 *          번들의 와이어 형식은 키트의 메시지 본문(`REFLECT` 구조체)이다. 두 클래스는 바이트를 쓰고 읽지 않고 항목만 내주고 받는다.
 *          GGPO 의 입력 큐(확인된 다음 프레임부터 전부), 언리얼의 `FSavedMove` 목록(확인된 이동까지 지운다),
 *          유니티 Netcode 의 `ICommandData`(최근 3개와 확인)에 해당한다.
 * @code
 *     // 보내는 쪽 — 틱마다
 *     (void)window.tryAppend( tick, input.data(), static_cast<int32>( input.size() ) );
 *     window.acknowledge( ackFromPeer );                   // 상대 메시지에서 꺼낸 "빈틈없이 받은 다음 틱"
 *     for ( int32 index = 0; index < window.getPendingCount(); ++index ) // 예산이 모자라면 앞에서부터 들어가는 만큼만
 *         body._listInput.push_back( window.getEntry( window.getFirstPendingTick() + index )._bytes );
 *     // 받는 쪽
 *     for ( each input ) (void)buffer.store( body._firstTick + index, input.data(), size ); // 창 밖 · 이미 받은 틱은 버린다
 *     reply._firstMissingInputTick = buffer.getFirstMissingTick();                          // 확인
 * @endcode
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct NetInputFormat
     * @brief 입력 한 틱의 크기 규칙입니다. 보내는 쪽과 받는 쪽이 같은 값을 쓴다(키트가 상수로 둔다).
     */
    struct NetInputFormat
    {
        int32 _fixedEntryBytes{ 0 }; ///< 0보다 크면 이 크기만 받는다(롤백 버튼은 1바이트)
        int32 _maxEntryBytes{ 255 }; ///< 크기가 정해지지 않은 입력의 상한. 넘는 입력은 넣지 않는다(`tryAppend`, `store` 가 false)

        /** @brief 이 형식에 실을 수 있는 항목 크기인지 반환합니다. */
        constexpr bool isValidEntrySize( int32 byteCount ) const
        {
            return _fixedEntryBytes > 0 ? byteCount == _fixedEntryBytes : 0 <= byteCount && byteCount <= _maxEntryBytes;
        }
    };

    /** @struct NetInputEntry @brief 틱 하나의 입력입니다. 링 버퍼의 한 슬롯이며, 빈 슬롯 표시는 `KeyedRingBuffer` 가 보관합니다. */
    struct NetInputEntry
    {
        vector<uint8> _bytes{};
        uint32        _tick{ 0 };
    };

    /** @brief 받는 창을 누가 옮기는지 정합니다. */
    ENUM()
    enum class NetInputWindowMode : uint8
    {
        Manual,       ///< 쓰는 쪽이 `setWindow` 로 옮긴다(롤백에서는 현재 프레임 ± 링 크기의 절반).
        FollowNewest, ///< 받은 가장 새 틱이 창 끝에 오도록 따라간다(권위 서버에서는 클라이언트 틱이 어디서 시작하든 받는다).
    };

    /**
     * @class NetInputSendWindow
     * @brief 내 입력을 틱 순서로 보관하고, 상대가 확인한 다음 틱부터 가장 새 틱까지를 번들에 실을 후보로 냅니다.
     * @details - 보관하는 것은 최근 `capacity` 틱이다. 그보다 오래 확인이 없으면 가장 오래된 것부터 잊는다.
     *            이런 일은 쓰는 쪽이 그 앞에서 멈췄거나(롤백의 최대 예측), 받는 쪽이 이미 지나간 틱일 때(권위 서버가 꺼낸 틱은 확인으로 넘어간다) 생긴다.
     *          - 예산이 모자라면 쓰는 쪽은 오래된 것부터 싣고 새 것은 다음 번들로 미룬다. 새 것부터 실으면 싣지 못한 오래된 것이 영구 빈틈이 된다.
     *          - 틱은 하나씩 증가한다. 같은 틱을 다시 넣으면 처음 값이 남는다(롤백은 멈춘 프레임에서 같은 프레임 입력을 다시 낸다).
     *            틱이 건너뛰면 앞 틱과 이어 실을 수 없으므로 그 틱부터 다시 쌓는다. 틱이 줄면(새 버전) 확인 위치까지 비운다.
     *          - 스레드 안전하지 않다(보내는 쪽 하나가 쓴다).
     */
    class SW_API NetInputSendWindow
    {
    public:
        NetInputSendWindow();

        /** @brief 최근 @p capacity 틱을 보관할 공간을 잡고 비웁니다. */
        void initialize( int32 capacity, const NetInputFormat& format );
        /** @brief 보관 중인 입력과 확인을 비웁니다(재연결, 새 버전). */
        void reset();
        /**
         * @brief @p tick 의 내 입력을 넣습니다. 형식에 맞지 않는 크기이거나 이미 있는 틱이면 넣지 않고 false 를 반환합니다(처음 값이 남는다).
         */
        [[nodiscard]] bool tryAppend( uint32 tick, const uint8* pData, int32 byteCount );
        /** @brief 상대가 빈틈없이 받은 다음 틱을 알립니다. 그 앞은 다시 싣지 않습니다. 줄어드는 값(늦게 도착한 옛 확인)과 아직 넣지 않은 틱은 무시합니다. */
        void   acknowledge( uint32 firstMissingTick );
        uint32 getLatestTick() const { return _latestTick; }
        /** @brief 다음 번들이 싣기 시작할 틱(확인되지 않은 가장 오래된 틱)입니다. */
        uint32 getFirstPendingTick() const;
        /** @brief 확인되지 않은 항목 수입니다. 다음 번들에 실을 후보입니다. */
        int32 getPendingCount() const;
        /** @brief 후보 틱 [`getFirstPendingTick`, `getFirstPendingTick` + `getPendingCount`) 의 항목입니다. 그 밖을 물으면 계약 위반이다. */
        const NetInputEntry& getEntry( uint32 tick ) const;

    private:
        KeyedRingBuffer<NetInputEntry> _listEntry; ///< 틱으로 찾는 링 버퍼. 보관 중인 틱 [_oldestTick, _latestTick] 은 항상 들어 있다.
        NetInputFormat                 _format;
        uint32                         _oldestTick; ///< 보관 중인 가장 오래된 틱(그 앞은 덮였거나 틱이 건너뛰었다).
        uint32                         _latestTick;
        uint32                         _firstUnacknowledgedTick; ///< 상대가 빈틈없이 받은 다음 틱.
        uint8                          _bHasEntry;
    };

    /**
     * @class NetInputReceiveBuffer
     * @brief 상대 입력을 틱별로 모으고 "빈틈없이 받은 다음 틱"(확인)을 계산합니다. 다시 보낸 틱과 창 밖 틱은 버립니다.
     * @details - 받는 창 [첫 틱, 끝)은 링 크기를 넘지 않는다. 그래서 창 안의 틱끼리는 링 슬롯을 덮어쓰지 않는다.
     *            창이 없으면 링을 한 바퀴 돈 먼 틱이 받아 둔 입력을 덮어쓴다.
     *            첫 틱은 줄지 않고 창 아래는 더 받지 않으므로, 확인도 첫 틱까지 넘어간다.
     *          - 깨진 번들(개수와 길이 상한 초과, 모자란 바이트)은 본문을 다 읽은 뒤에야 넣으므로 하나도 들어오지 않는다.
     *          - 스레드 안전하지 않다(받는 쪽 하나가 쓴다). 읽기만 하는 `get*` 과 `find*` 는 쓰기와 겹치지 않으면 여러 스레드가 함께 불러도 된다.
     */
    REFLECT( DevReflect )
    class SW_API NetInputReceiveBuffer
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief `setWindow` 의 끝을 정하지 않을 때 쓰는 값입니다. 창 첫 틱에 링 크기를 더한 곳까지 받습니다. */
        static constexpr uint32 kNoWindowEnd = constant::invalid_index::kUint32;

        NetInputReceiveBuffer();

        /** @brief @p capacity 슬롯의 링을 잡고 비웁니다. 창은 [0, @p capacity) 에서 시작합니다. */
        void initialize( int32 capacity, const NetInputFormat& format, NetInputWindowMode mode );
        /**
         * @brief 받는 창을 [@p first, @p end) 로 옮깁니다. 첫 틱은 줄지 않고, 끝은 첫 틱에 링 크기를 더한 값으로 잘립니다.
         *        창 아래는 더 받지 않으므로 확인(`getFirstMissingTick`)도 첫 틱까지 넘어갑니다. 다 쓴 틱을 놓을 때(권위 서버가 꺼낸 틱) 부릅니다.
         */
        void setWindow( uint32 first, uint32 end );
        /** @brief 입력 하나를 넣습니다. 창 밖이거나 이미 있는 틱이거나 형식에 맞지 않는 크기면 넣지 않고 false 를 반환합니다. */
        [[nodiscard]] bool store( uint32 tick, const uint8* pData, int32 byteCount );

        /** @brief @p tick 이하이고 @p lowestTick 이상인 틱 중 가장 새로 받은 것을 반환합니다. 링 한 바퀴 안까지만 봅니다. 없으면 nullptr 입니다. */
        const NetInputEntry* findLatestAtOrBefore( uint32 tick, uint32 lowestTick ) const;
        /** @brief 창 안에 받아 둔 가장 오래된 틱을 반환합니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findOldestTick() const;
        /** @brief 빈틈없이 받은 다음 틱을 반환합니다. 상대에게 돌려주는 확인 값이며, 창 아래로 놓은 틱은 받은 것으로 칩니다. */
        uint32 getFirstMissingTick() const { return _firstMissingTick; }
        uint32 getWindowFirst() const { return _windowFirst; }

    private:
        bool canStore( uint32 tick ) const;
        void followTick( uint32 tick );
        void advanceFirstMissingTick();
        /** @brief 받은 입력, 창, 확인을 비웁니다(재연결, 새 버전). */
        void reset();
        /** @brief 그 틱의 입력을 반환합니다. 없으면(받지 못했거나 링에서 덮였다) nullptr 입니다. */
        FUNCTION( TestCallable )
        const NetInputEntry* find( uint32 tick ) const;

    private:
        KeyedRingBuffer<NetInputEntry> _listEntry; ///< 틱으로 찾는 링 버퍼. 받는 창이 링 크기를 넘지 않으므로 창 안의 틱끼리 덮어쓰지 않는다.
        NetInputFormat                 _format;
        uint32                         _windowFirst;

        PROPERTY( NoSave )
        uint32             _windowEnd;
        uint32             _firstMissingTick;
        NetInputWindowMode _mode;
    };
} // namespace sw
