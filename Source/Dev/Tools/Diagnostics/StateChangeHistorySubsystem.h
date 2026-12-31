/**
 * @file StateChangeHistorySubsystem.h
 * @brief 상태 변경 이력 — 실행 중 머티리얼 값 · 블랙보드 값을 누가 무엇에서 무엇으로 바꿨는지, 게임 동작을 누가 불러 어떻게 끝났는지 모읍니다.
 * @details 엔진 창구 `IStateChangeListener` 에 걸린다. DevTools 에 있어 배포 구성에는 없다. 기본은 모든 종류가 꺼져 있다 — 켜면 세터마다 값을 글로 뜨고 호출 스택을 잡는다.
 *          켜고 끄기는 개발 명령 `state.changes`, 보기는 HUD `statechanges` 섹션이고 머티리얼 종류는 에디터 렌더 디버거 창에도 있다(언리얼 Visual Logger · Gameplay Debugger 의 행동 기록 자리).
 *          드라이버 디버거(RenderDoc)는 바뀐 값은 보여도 바꾼 코드를 모른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Diagnostics/Observability/IStateChangeListener.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class StateChangeHistorySubsystem
     * @brief 상태 변경의 기록부입니다. 엔진 서비스이고 스레드 안전합니다(세터는 씬 로드 워커 · 병렬 틱에서도 불린다). 기록은 게임이 끝난 뒤에도 읽으므로 다음 게임이 시작할 때 비웁니다.
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API StateChangeHistorySubsystem final : public Subsystem
    {
    public:
        /**
         * @brief 변경 기록 한 줄입니다.
         * @details 머티리얼은 같은 자리에서 되풀이해 바꾸면(애니메이션) 한 줄에 겹쳐 센다. 블랙보드 · 동작은 일어난 차례가 내용이라, 그 주인의 바로 앞 줄과 똑같을 때(매 틱 `Running`)만 겹친다.
         */
        struct Record
        {
            string          _ownerName; ///< `StateChange::_ownerName`
            string          _previous;  ///< 마지막 변경의 앞 값
            string          _current;
            hashed_string   _name;              ///< `StateChange::_name`
            CallStack       _stack{};           ///< 마지막 변경을 부른 자리
            const void*     _pOwner{ nullptr }; ///< 가르는 데만 쓴다 — 따라가지 않는다
            uint64          _serial{ 0 };       ///< 마지막 변경의 번호(클수록 최근)
            uint32          _count{ 0 };        ///< 이 줄에 겹친 변경 수
            StateChangeType _type{ StateChangeType::Parameter };
        };

        REFLECT_BODY( DevReflect );
        static constexpr uint32                   kCapacity        = 256;                                      ///< 종류마다의 줄 수 상한. 넘으면 그 종류에서 가장 오래전에 바뀐 줄이 밀린다
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 진단 기록
        SW_SUBSYSTEM_NAME( "StateChangeHistorySubsystem", MemoryTag::EngineMisc );

        StateChangeHistorySubsystem();

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;

        [[nodiscard]] bool isRecording( StateChangeType type ) const { return ( _recordingMask.load( std::memory_order_relaxed ) & makeBit( type ) ) != 0; }
        void               setRecording( StateChangeType type, bool bRecording );
        /** @brief 모든 종류를 한 번에 켜거나 끕니다. */
        void setAllRecording( bool bRecording ) { _recordingMask.store( bRecording ? kAllTypeMask : 0u, std::memory_order_relaxed ); }
        /** @brief 켜진 종류를 보이는 글입니다: 모두면 `on`, 없으면 `off`, 일부면 그 이름들. */
        [[nodiscard]] string describeRecording() const;
        void                 clear();
        /** @brief 기록이 바뀔 때마다 오르는 번호입니다. 같으면 다시 복사할 까닭이 없다. */
        [[nodiscard]] uint64 getSerial() const { return _serial.load( std::memory_order_acquire ); }
        /** @brief 기록을 최근 것부터 복사합니다. */
        void copyRecords( vector<Record>& outListRecord ) const;
        /** @brief 줄 하나의 대상을 보이는 글입니다(`종류 주인 이름`). 이름을 모르는 주인은 주소로 가른다. */
        [[nodiscard]] static string formatTarget( const Record& record );
        /**
         * @brief 바꾼 코드 한 줄(`함수 (파일:줄)`)입니다. 세터 안의 프레임은 건너뛴다. 심볼을 풀 수 없으면 빈 글입니다.
         * @details 심볼 변환은 전역 잠금을 잡고 느려 스택마다 한 번만 풀고 담아 둔다. 보는 쪽(HUD · 명령 · 에디터)만 부른다.
         */
        [[nodiscard]] string findCaller( const CallStack& stack ) const;
        /** @brief 엔진 창구로 이 기록부를 봅니다. 등록이 이것을 그 칸에 건다. */
        IStateChangeListener& getStateChangeListener() { return _stateChangeListener; }

    private:
        /** @brief 엔진 창구 구현입니다. 다중 상속 대신 멤버로 건다(`AssetLoadProfilerSubsystem` 과 같은 꼴). */
        class StateChangeListener final : public IStateChangeListener
        {
        public:
            explicit StateChangeListener( StateChangeHistorySubsystem& owner )
                : _owner{ owner }
            {
            }

            bool isRecording( StateChangeType type ) const override { return _owner.isRecording( type ); }
            void recordStateChange( const StateChange& change ) override { _owner.record( change ); }

        private:
            StateChangeHistorySubsystem& _owner;
        };

        static constexpr uint32 makeBit( StateChangeType type ) { return 1u << static_cast<uint32>( type ); }

        void record( const StateChange& change );
        /** @brief 심볼로 푼 스택 글 @p stackText 에서 세터 밖의 첫 프레임을 골라 줄 번호 표시를 뗀 글입니다. 없으면 빈 글입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static string_view findCallerLine( string_view stackText );

    private:
        static constexpr uint32 kAllTypeMask = ( 1u << static_cast<uint32>( StateChangeType::Count ) ) - 1u;

        mutable mutex                                    _mutex;
        vector<Record> _listRecord                       SW_GUARDED_BY( _mutex );
        mutable unordered_map<uint64, string> _mapCaller SW_GUARDED_BY( _mutex ); ///< 스택 해시마다 푼 호출 줄
        atomic<uint64>                                   _serial;
        atomic<uint32>                                   _recordingMask; ///< 켜진 종류의 비트(`makeBit`). 세터가 워커에서도 읽는다
        StateChangeListener                              _stateChangeListener;

        SW_SUBSYSTEM_SLOT( StateChangeHistorySubsystem, Optional, HostOnly );
    };
} // namespace sw
