/**
 * @file ReplayRecorder.h
 * @brief 리플레이 기록기입니다. 틱마다 의도 · 프레임 dt · 씨앗 · 비동기 도착 · 복원 표시 · 키 스냅샷 · 상태 해시를 `.swreplay`(`ReplayFile`) 덩이로 더합니다.
 * @details 덩이 바이트(틱은 덩이 머리에 있다):
 *          | 트랙 | 바이트 |
 *          | --- | --- |
 *          | `Intent` | 비트 스트림: 새 트랙 수(가변 정수) · 새 트랙마다 이름(blob) + 종류(가변 정수, `ControlIntentTrackType`), 의도 수(가변 정수) · 의도마다 트랙 번호(가변 정수) + `ControlIntent::write` |
 *          | `FrameDelta` | dt 초 f32 |
 *          | `Seed` | 씨앗 u64 |
 *          | `Arrival` | 도착한 것의 id u64(스트리밍 셀 · 로드한 에셋) |
 *          | `Restore` | 되돌아간 키 틱 u32 |
 *          | `KeySnapshot` | 키 상태 바이트 그대로 |
 *          | `StateHash` | 상태 해시 u64 |
 *          | `ObjectHashes` | 오브젝트마다 이름 해시 u32 + 오브젝트 해시 아래 u32(`GameObjectHash::appendDigest`, 개발 구성만) |
 *          폰 번호는 그 파일에서 폰이 처음 보인 차례(`ControlIntentHistory` 의 트랙 번호)이고, 이름은 처음 보인 틱의 덩이에만 싣는다.
 *          읽기는 `ControlIntentHistory::readChunks` 다. 언리얼 `UDemoNetDriver` 가 틱마다 패킷 덩이를 스트리머에 넘기는 자리이고, 패킷 대신 의도를 싣는다.
 *
 *          기록은 `start` 로만 시작하고, `start` 가 세계의 지금 틱에서 첫 키를 찍는다. 첫 키를 찍지 못하면 기록기가 생기지 않는다. 재생은 그 키로 되돌린 자리에서
 *          시작하므로(`ReplayPlayer::open`) 세계가 어느 틱에 서 있는지 가정하지 않는다. 언리얼 데모도 녹화를 시작할 때 첫 체크포인트를 남긴다.
 *          키는 세계(`IIntentRewindTarget::captureKey`)에서만 받는다. 덩이의 틱도 모두 세계의 지금 틱(`IIntentRewindTarget::getTick`)이고 부르는 쪽은 틱을 넘기지 않는다.
 *          틱을 받으면 씨앗 · 도착처럼 틱 밖에서 오는 값을 아무 틱에나 적을 수 있다. 기록과 재생이 같은 자리에서 같은 틱을 읽어야 같은 틱에 돌려준다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Replay/ReplayFile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ControlIntentHistory;
    class ControlSystem;
    class IIntentRewindTarget;
    struct GameObjectHash;

    enum class ControlIntentTrackType : uint8;

    /**
     * @class ReplayRecorder
     * @brief 세계 하나를 기록해 파일 하나에 덩이를 더하는 기록기입니다. 의도는 기록 하나(`ControlIntentHistory`)에서만 받습니다(폰 번호가 그 기록의 트랙 번호라서). 게임 스레드에서 씁니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API ReplayRecorder
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief @p world 의 지금 틱에서 첫 키를 찍고, @p buildID(보통 `ModuleRegistrationHostSubsystem::findThisBuildID`)를 찍은 기록을 시작합니다. 세계는 기록기보다 오래 살아야 합니다.
         * @param keyIntervalTicks 탐색용 키를 찍을 틱 간격(`captureKeyIfDue`). 0 이면 거절한다
         * @return 간격이 0 이거나 첫 키를 찍지 못하면 실패입니다. 첫 키 없는 기록은 시작하지 않습니다.
         */
        [[nodiscard]] static expected<ReplayRecorder> start( uint64 buildID, IIntentRewindTarget& world, uint32 keyIntervalTicks );
        /**
         * @brief @p history 고리에 남은 모든 틱의 의도를 이른 것부터 @p inoutFile 에 `Intent` 덩이로 더합니다. 시간 · 키가 없는 파일이라 `ReplayPlayer` 는 열지 않고 `intent.play` 가 튼다.
         * @details 고리가 돌아 앞을 잊은 트랙은 남은 틱부터 실리고 경고한다. 그 파일은 씬 처음부터 재생하면 맞지 않는다.
         * @return 의도 하나라도 쓰지 못하면 false 입니다(그때까지의 덩이는 남는다).
         */
        [[nodiscard]] static bool appendIntentHistory( const ControlIntentHistory& history, ReplayFile& inoutFile );

        /** @brief 붙지 않은 기록기만 옮깁니다(`start` 의 반환). 붙은 기록기는 조종 시스템이 주소를 들고 있다. */
        ReplayRecorder( ReplayRecorder&& other ) noexcept;
        ReplayRecorder( const ReplayRecorder& )            = delete;
        ReplayRecorder& operator=( const ReplayRecorder& ) = delete;
        ReplayRecorder& operator=( ReplayRecorder&& )      = delete;
        /** @brief 조종 시스템에 붙어 있으면 뗍니다. 기록기가 먼저 사라져도 조종 시스템에 주소가 남지 않는다. */
        ~ReplayRecorder();

        /**
         * @brief 조종 시스템이 틱마다 이 기록기에 넣고 있으면 true 입니다(`ControlSystem::attachReplayRecorder`).
         * @details 조종 시스템이 사라지면(장면을 내림 · 마지막 폰이 빠짐 · 키 복원) 그 소멸자가 연결을 끊어 false 가 된다. 기록 세션은 이것으로 끊김을 알고, 사라진 장면을 만지지 않는다.
         */
        bool isAttached() const { return _pControlSystem != nullptr; }

        /**
         * @brief 렌더 프레임 하나를 돌기 전에 부릅니다. 다음에 돌 틱이 간격의 배수이고 그 틱의 키가 아직 없으면 키를 찍습니다.
         * @param frameDeltaSeconds 이번 프레임이 세계에 넘길 게임 dt. 0 이면 틱이 돌지 않는 프레임이라 찍지 않고 지금 틱의 키를 낡았다고 표시해,
         *        그 틱이 실제로 도는 첫 프레임(dt > 0)에서 다시 찍는다. dt 0 프레임(정지 · 시나리오 시작 전 붙잡기)에 바뀐 상태가 키에 들어야 재생이 같은 자리에서 시작한다.
         * @return 찍어야 했는데 찍지 못하면 오류를 남기고 false 입니다. 기록은 이어지지만 그 틱으로는 탐색하지 못합니다.
         */
        [[nodiscard]] bool captureKeyIfDue( GameSeconds frameDeltaTime );
        /**
         * @brief @p history 에서 지금 틱의 의도를 트랙마다 찾아(`findIntent`) `Intent` 덩이 하나로 더합니다. 처음 보는 트랙의 이름도 함께 싣습니다.
         * @return 의도 하나라도 쓰지 못하면(`ControlIntent::write`) 덩이를 더하지 않고 false 입니다. 그 틱에 의도도 새 폰도 없으면 덩이 없이 true 입니다.
         */
        [[nodiscard]] bool recordIntents( const ControlIntentHistory& history );
        /** @brief 지금 틱을 돌 dt 입니다. 조종 시스템이 틱 번호를 올리기 전에 부른다. */
        void recordFrameDelta( GameSeconds deltaTime );
        /**
         * @brief 기록 안에서 새로 뽑힌 씨앗입니다. 원천은 `WorldSeed::makeForWorld` 의 운영체제 난수 갈래(서버 권위 월드) 하나이고 기록 세션의 받는 칸(`WorldSeedSink`)을 거쳐 온다.
         *        정해진 씨앗(`makeFixed` · 혼자 하는 판)은 같은 빌드에서 같은 값이라 싣지 않는다. 재생은 같은 틱에 그 값을 돌려줘야 한다(언리얼 데모도 서버 난수를 패킷으로 받아 다시 뽑지 않는다).
         */
        void recordSeed( uint64 seed );
        /**
         * @brief 비동기로 도착한 것(스트리밍 셀 · 에셋)입니다. 원천은 `SceneStreamingSubsystem` 의 조각이 `Loaded` 로 오른 것이고(`SceneStreamingSubsystem::Grid::collectLoadedCellKeysSince`) id 는 셀 키다.
         *        기록 세션(`ReplaySubsystem`)이 프레임 앞에서 거둬 다음에 돌 틱에 적는다. 재생은 그 틱까지 도착을 붙잡고 그 틱에 내놓는다.
         */
        void recordArrival( uint64 arrivalID );
        /**
         * @brief 지금 틱의 키를 찍고 그 키로 돌아온다는 표시(`Restore`)를 더합니다. 찍은 키 바이트를 @p outKeyBytes 로 냅니다.
         * @details 로컬 킬캠이 기록 밖에서 장면을 돌린 뒤 이 자리로 돌아올 때 쓴다(`ReplaySubsystem::startKillcam`). 재생기도 이 틱에 같은 키로 되돌리므로(`ReplayPlayer`)
         *          기록 밖에서 바뀐 상태(죽음을 낸 치트 · 손 조작)나 복원이 완전하지 않은 몫도 재생이 그대로 따라간다.
         * @return 키를 찍지 못하면 false 이며 아무것도 더하지 않는다.
         */
        [[nodiscard]] bool captureRestorePoint( vector<uint8>& outKeyBytes );
        /** @brief 지금 틱 첫머리의 상태 해시입니다(`ControlSystem` 이 그 틱의 조종 단계 첫머리에서 잰다). */
        void recordStateHash( uint64 stateHash );
        /**
         * @brief 지금 틱 첫머리의 오브젝트별 해시를 요약(`GameObjectHash::appendDigest`)으로 더합니다. 조종 시스템이 개발 구성에서만 부른다.
         * @details 재생이 갈리면 재생기가 이 요약과 재생 쪽 목록을 견주어 `Replay.Diverged` 에 오브젝트 이름을 싣는다. 배포 기록에는 이 덩이가 없고 갈림 글에 이름이 빠진다.
         */
        void recordObjectHashes( const vector<GameObjectHash>& listObject );

        /** @brief 첫 키를 찍은 틱(기록을 시작한 틱)입니다. */
        uint32 getStartTick() const { return _startTick; }
        /**
         * @brief 조종 시스템이 이 기록기를 받을 틱입니다(`ControlSystem::attachReplayRecorder`). 처음은 시작 틱이고, 떼면 그 시스템이 서 있던 틱이 된다.
         * @details 덩이는 틱마다 빈틈 없이 이어져야 재생이 연다. 킬캠이 기록기를 떼고 지난 틱을 돈 뒤 죽은 자리 키로 돌아오면 새로 선 조종 시스템이 뗀 틱에 서므로 다시 붙는다.
         */
        uint32            getAttachTick() const { return _attachTick; }
        const ReplayFile& getFile() const { return _file; }
        /** @brief 기록을 끝내며 파일을 넘깁니다(복사하지 않는다). 이 기록기는 비어 있으니 곧 버려야 한다. */
        [[nodiscard]] ReplayFile takeFile() { return std::move( _file ); }

    private:
        // 연결(`_pControlSystem`)은 두 쪽이 함께 맺고 끊는다. 조종 시스템만 이 칸을 쓴다.
        friend class ControlSystem;

        /** @brief 파일에 이름을 실은 트랙 하나입니다. 자리 번호가 파일의 트랙 번호다. */
        struct NamedTrack
        {
            hashed_string          _name;
            uint32                 _lastTick{ 0 };     ///< 의도를 마지막으로 쓴 틱(`_bWritten` 일 때만 뜻이 있다)
            ControlIntentTrackType _type{};            ///< 같은 이름이라도 종류가 다르면 다른 파일 트랙이다
            bool                   _bWritten{ false }; ///< 의도를 한 번이라도 썼다
        };

        ReplayRecorder( uint64 buildID, IIntentRewindTarget& world, uint32 keyIntervalTicks );

        /** @brief 세계의 지금 틱에서 키를 찍어 덩이로 더합니다. 찍지 못하면 false 입니다. */
        [[nodiscard]] bool captureKey();
        /**
         * @brief `recordIntents` · `appendIntentHistory` 의 몸통입니다. @p inoutListTrack 은 파일에 이미 이름을 실은 트랙이고, 그 자리 번호가 파일의 트랙 번호입니다.
         * @details 파일의 트랙 번호를 의도 기록의 트랙 번호와 따로 둔다. 키 복원(킬캠 복귀)이 조종 시스템을 새로 지으면 의도 기록이 비고 트랙 차례가 바뀌어도 같은 폰은 같은 번호로 실린다.
         *          읽기(`ControlIntentHistory::readChunks`) · 재생(`IntentPlayback`)도 폰을 이름으로 찾는다.
         * @param nameThroughTrackCount 이 덩이가 적어도 이름을 실을 의도 기록 트랙 수. 이 틱에 의도가 있는 트랙은 이 값과 상관없이 싣는다
         */
        [[nodiscard]] static bool appendIntents( ReplayFile& inoutFile, vector<NamedTrack>& inoutListTrack, uint32 tick, const ControlIntentHistory& history, int32 nameThroughTrackCount );
        /** @brief 세계의 지금 틱에 @p track 덩이로 @p bytes 를 더합니다. */
        void addChunkNow( ReplayTrack track, vector<uint8>&& bytes );
        /** @brief 지금 틱에서 키 틱 @p keyTick 으로 되돌아간다는 표시입니다. 되돌리기 전에 부른다. */
        FUNCTION( TestCallable )
        void recordRestore( uint32 keyTick );

    private:
        ReplayFile           _file;
        IIntentRewindTarget* _pWorld;           ///< 키를 찍을 세계(빌린 것)
        uint32               _keyIntervalTicks; ///< 0 이 아니다(`start` 가 거절한다)
        uint32               _startTick;
        uint32               _attachTick;        ///< 조종 시스템이 받을 틱(`getAttachTick`). 떼는 조종 시스템이 쓴다
        uint32               _lastKeyTick;       ///< 마지막으로 키를 찍은 틱
        vector<NamedTrack>   _listNamedTrack;    ///< 파일에 이미 이름을 실은 트랙(자리 번호가 파일의 트랙 번호)
        ControlSystem*       _pControlSystem;    ///< 틱마다 넣는 조종 시스템(붙지 않았으면 nullptr). 먼저 사라지는 쪽이 끊는다
        uint8                _bLastKeyStale : 1; ///< 마지막 키를 찍은 뒤 그 틱에서 dt 0 프레임이 돌았다(상태가 바뀌었을 수 있다)
    };
} // namespace sw
