/**
 * @file ReplayPlayer.h
 * @brief 리플레이 재생기입니다. `.swreplay`(`ReplayFile`)의 틱을 세계(`IIntentRewindTarget`)에 다시 돌리며 틱마다 기록한 상태 해시와 견주고, 갈라지면 멈춥니다.
 * @details 세계가 의도를 싣는다. 장면 세계(`ControlSceneRewindTarget`)는 파일에서 읽은 의도 기록(`ControlIntentHistory::readChunks`)으로 폰을 몬다. 재생기는 시간만 다룬다.
 *          - 배속: 렌더 프레임 하나에 돌 기록 틱 수(`setTicksPerFrame`, 0 이면 멈춤). 시간 배율을 쓰지 않는다. 고정 틱이 그대로여야 같은 궤적이라서다
 *            (언리얼 `UDemoNetDriver` 는 월드 시간 배율로 배속을 내 물리 스텝이 바뀐다).
 *          - 탐색: 목표 이하의 가장 가까운 키 스냅샷으로 되돌린 뒤 목표까지 렌더 프레임마다 정한 틱 수만큼 나눠 다시 돈다. 앞으로 가는 탐색도 목표 앞의 키가 지금보다 뒤면 그 키로 건너뛴다.
 *          - 시간: 틱마다 기록한 dt(`FrameDelta` 덩이)로 돈다. 기록 구간 안에 dt 가 빠진 틱이 있으면 열지 않는다(고정 dt 로 메우면 궤적이 말없이 달라진다).
 *          - 검증: 틱마다 세계가 그 틱 안의 해시 자리(기록과 같은 지점, `IIntentRewindTarget::stepReplayTick`)에서 잰 해시를 그 틱의 `StateHash` 덩이와 견준다
 *            (키로 되돌린 직후의 틱도 견주어 복원이 같은 상태인지 본다). 다르면 `Replay.Diverged`(기록에 오브젝트 요약이 있으면 다른 오브젝트 이름까지)를 남기고 그 틱을 돈 자리에서 멈춘다.
 *            결정성 락스텝 도구(Photon Quantum 의 체크섬 갈림 덤프)처럼 틀린 틱에서 바로 범위를 좁히되, 상대 프로세스가 없으니 기록이 오브젝트 해시를 들고 온다.
 *            갈라진 뒤의 그림은 기록과 다른 게임이라 보여 줄 까닭이 없다.
 *          - 복원: `Restore` 덩이가 있는 틱은 돌기 전에 그 틱에 찍은 키로 돌아간다(로컬 킬캠 복귀, `ReplayRecorder::captureRestorePoint`). 기록한 게임이 돌아간 자리와 같은 상태에서 잇는다.
 *          게임 스레드 하나에서 씁니다. 파일과 세계는 재생기보다 오래 살아야 합니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

namespace sw
{
    class IIntentRewindTarget;
    class ReplayFile;

    /**
     * @class ReplayPlayer
     * @brief 파일 하나를 세계 하나에 트는 재생기입니다.
     */
    class SW_GAME_API ReplayPlayer
    {
    public:
        /** @brief 틱 하나의 기록 해시입니다(`.cpp` 의 해시 모으기도 쓴다). */
        struct HashEntry
        {
            uint32 _tick{ 0 };
            uint64 _hash{ 0 };
        };

        ReplayPlayer();

        /**
         * @brief @p file 을 @p pWorld 에 엽니다. 세계가 파일의 트랙을 읽고(`IIntentRewindTarget::loadRecording`) 기록을 시작한 틱의 키로 되돌아간다. 세계가 어느 틱에 서 있었는지는 상관없다.
         * @param maxSeekTicksPerFrame 탐색 중 렌더 프레임 하나에 돌 틱 수의 상한(0 이면 거절)
         * @return 세계가 없거나, 상한이 0 이거나, dt 덩이가 없거나 · 틱이 빠지거나 겹치거나 · 값이 양의 유한수가 아니거나, 첫 dt 틱의 키가 없거나,
         *         세계가 트랙을 읽지 못하거나 첫 키로 되돌리지 못하면 오류를 남기고 false 입니다. 재생기는 이전 상태 그대로입니다.
         */
        [[nodiscard]] bool open( const ReplayFile& file, IIntentRewindTarget* pWorld, uint32 maxSeekTicksPerFrame );
        /** @brief 렌더 프레임 하나에 돌 기록 틱 수입니다. 0 이면 멈춥니다. */
        void   setTicksPerFrame( uint32 ticksPerFrame ) { _ticksPerFrame = ticksPerFrame; }
        uint32 getTicksPerFrame() const { return _ticksPerFrame; }
        /**
         * @brief 틱 @p targetTick 으로 가는 탐색을 시작합니다(파일 끝을 넘으면 끝 틱으로). 목표 이하의 가장 가까운 키로 되돌려야 하면 되돌립니다.
         * @return 뒤로 가는데 목표 이하의 키가 없거나 되돌리지 못하면 오류를 남기고 false 이며 세계는 그대로입니다.
         */
        [[nodiscard]] bool seek( uint32 targetTick );
        /** @brief 렌더 프레임 하나입니다. 탐색 중이면 탐색 상한만큼, 아니면 배속만큼 틱을 돕니다. 갈라졌거나 끝났으면 아무것도 하지 않습니다. */
        void update();

        bool isSeeking() const { return _bSeeking != SW_FALSE; }
        bool hasDiverged() const { return _bDiverged != SW_FALSE; }
        /**
         * @brief 갈라진 틱(그 틱의 해시 자리에서 잰 해시가 달랐다)입니다. 갈라지지 않았으면 의미가 없습니다.
         * @details 해시가 달랐으면 세계는 그 틱을 돈 뒤(`getDivergedTick() + 1`)에 서 있다.
         */
        uint32 getDivergedTick() const { return _divergedTick; }
        /**
         * @brief 갈라진 틱에서 기록과 다른 오브젝트 이름을 쉼표로 이은 글입니다(`Replay.Diverged` 에 싣는 글과 같다). 갈라지지 않았으면 빈 글입니다.
         * @details 기록의 오브젝트 요약(`ReplayTrack::ObjectHashes`)과 세계의 목록(`IIntentRewindTarget::findTickObjectHashes`)을 견준다. 둘 중 하나가 없으면(배포 기록) 모른다고 적는다.
         */
        const string& getDivergedObjects() const { return _divergedObjects; }
        /** @brief 기록을 시작한 틱(dt 가 있는 첫 틱)입니다. */
        uint32 getFirstTick() const { return _firstTick; }
        /** @brief 기록이 끝나는 틱(dt 가 있는 마지막 틱 + 1)입니다. 세계가 이 틱에 서면 끝입니다. */
        uint32 getEndTick() const { return _endTick; }
        /** @brief 세계가 서 있는 틱(다음에 돌 틱)입니다. 열기 전이면 0 입니다. */
        uint32 getTick() const;
        bool   isFinished() const;
        /**
         * @brief 틱 @p tick 이 시작하는 기록 시간(그 앞 틱들의 기록 dt 합)입니다. `findTickAtTime` 의 짝이라 이 값을 넣으면 같은 틱이 나옵니다.
         * @details 첫 틱 이하는 0, 끝 틱 이상은 기록 길이입니다. 재생 막대의 시각 글과 1 초 되감기가 쓴다.
         */
        Duration findTimeAtTick( uint32 tick ) const;
        /**
         * @brief 기록 끝에서 기록 시간 @p length 만큼 앞의 틱입니다. 로컬 킬캠이 같은 기록의 마지막 N 초를 다시 틀 때 탐색 목표로 쓴다.
         * @details 길이가 기록보다 길면 첫 틱, 0 이하면 끝 틱입니다. 틱 경계에 걸치면 그 시간을 덮는 틱(`findTickAtTime`)이라 구간이 @p length 보다 조금 길 수 있다.
         */
        uint32 findTickBeforeEnd( Duration length ) const;
        /**
         * @brief 기록을 시작한 뒤 기록 시간 @p elapsed(틱마다의 기록 dt 합)에 돌고 있던 틱입니다. 0 이하면 첫 틱, 기록 길이를 넘으면 끝 틱입니다.
         * @details `replay.seek <초>` 가 초를 틱으로 바꾼다. 기록 dt 가 틱마다 달라 고정 dt 로 나누면 다른 틱에 선다.
         */
        uint32 findTickAtTime( Duration elapsed ) const;

        /**
         * @brief 두 기록의 상태 해시(`StateHash` 덩이)를 틱마다 견주어 처음 다른 틱을 찾습니다. 두 기록이 함께 덮는 틱 구간만 보고, 그 안에서 한쪽에만 해시가 있는 틱도 다른 틱입니다.
         * @details 같은 틱의 해시가 여럿이면(기록 중 되감기) 재생과 같이 처음 것을 본다. `replay.diff` 가 쓴다.
         * @return 다른 틱이 없거나 함께 덮는 구간이 없으면 빈 값입니다. 해시 덩이가 8 바이트가 아니면 오류입니다.
         */
        [[nodiscard]] static expected<optional<uint32>> findFirstHashMismatch( const ReplayFile& left, const ReplayFile& right );

    private:
        /** @brief 지금 틱을 기록 dt 로 돌고 그 틱의 해시를 견줍니다. 갈라졌으면(기록 앞 틱이면 돌지 않고) false 입니다. */
        bool stepVerified();
        /** @brief 갈라진 틱 @p tick 의 기록 요약과 세계의 오브젝트 목록을 견주어 `_divergedObjects` 를 채웁니다. */
        void describeDivergedObjects( uint32 tick );

    private:
        /** @brief 키 스냅샷 덩이 하나의 자리입니다. */
        struct KeyEntry
        {
            uint32 _tick{ 0 };
            size_t _chunkIndex{ 0 };
        };
        const ReplayFile*    _pFile;
        IIntentRewindTarget* _pWorld;
        vector<KeyEntry>     _listKey;       ///< 틱 오름차순
        vector<KeyEntry>     _listRestore;   ///< 복원 표시의 틱과 돌아갈 키 덩이(틱 오름차순)
        vector<HashEntry>    _listHash;      ///< 틱 오름차순
        vector<float32>      _listDelta;     ///< 틱 `_firstTick + 자리` 의 기록 dt(빈틈 없음)
        vector<Duration>     _listTickStart; ///< 틱 `_firstTick + 자리` 가 시작하는 기록 시간(앞 dt 의 합, 끝 틱까지 `_listDelta` 보다 하나 많다). 막대가 프레임마다 묻는 시간을 dt 전부를 더하지 않고 찾는다
        uint32               _firstTick;     ///< dt 가 있는 첫 틱(기록을 시작한 틱)
        uint32               _endTick;
        uint32               _ticksPerFrame;
        uint32               _maxSeekTicksPerFrame;
        uint32               _seekTarget;
        uint32               _divergedTick;
        string               _divergedObjects; ///< `getDivergedObjects`
        uint8                _bSeeking  : 1;
        uint8                _bDiverged : 1;
    };
} // namespace sw
