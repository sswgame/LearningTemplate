/**
 * @file ActionStageRun.h
 * @brief 스테이지 한 판을 진행합니다. 체크포인트(지나간 것만 인정하고 되돌아가지 않음), 목숨과 재시작, 비밀 수집품(체크포인트를 지나야 확정되고, 그 전에 죽으면 다시 놓임), 클리어 시간, 피격 수, 등급(시간, 피격, 수집의 가중 점수)을 다룹니다.
 * @details 시간은 `update` 로만 흐른다(고정 걸음이면 결정적이다). 목숨이 0이 되면 게임 오버이고, `restartStage` 로 스테이지를 처음부터 다시 시작한다(시간, 수집, 피격도 처음부터 다시 센다).
 *          체크포인트는 공통 `CheckpointState`(앞으로만 · 한 번뿐, 순번은 스테이지 목록 자리)다 — 부활 자리 고르기(`RespawnFlow` 의 `LastCheckpoint`)가 그 기록을 그대로 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/CheckpointState.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnFlow.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class PlatformTileMap;

    /**
     * @class ActionPlatformerRespawnWorld
     * @brief 칸 지형과 몸 반 크기를 빌려 설 자리를 답합니다. 지형보다 오래 살지 않습니다(걸음마다 만들어 넘긴다).
     */
    class SW_KIT_API ActionPlatformerRespawnWorld final : public IRespawnWorld
    {
    public:
        ActionPlatformerRespawnWorld( const PlatformTileMap& map, const float2& halfExtents );

        /** @brief @p position(몸 가운데)이 설 자리면 그대로, 아니면 @p radius 안 가장 가까운 설 자리(칸 가운데, 발이 칸 위)입니다. */
        [[nodiscard]] optional<float3> findSafeLocation( const float3& position, float32 radius ) const override;
        [[nodiscard]] bool             isLocationReady( const float3& position ) const override;

    private:
        /** @brief 칸 (@p x, @p y) 가 몸이 설 칸인지(그 칸이 비고 아래 칸이 밟히는 땅인지) 봅니다. */
        bool isStandingCell( int32 x, int32 y ) const;

    private:
        const PlatformTileMap* _pMap; ///< 빌림(생성자가 받은 참조)
        float2                 _halfExtents;
    };
} // namespace sw

namespace sw
{
    struct ActionStageDef;

    class ActionPlatformerCatalog;
    class Archive;

    /** @brief 한 판의 진행 상태입니다. 어떻게 끝났는지는 `ActionStageRun::getResult`(`MatchResult`)가 말한다. */
    ENUM()
    enum class ActionStageState : uint8
    {
        NotStarted = 0,
        Playing,
        Finished ///< 깼거나(Win) 목숨이 다 떨어졌다(Lose)
    };

    /** @brief 깬 결과입니다. */
    struct ActionStageResult
    {
        hashed_string _grade{}; ///< 비어 있으면 어떤 등급의 최소 점수에도 못 미쳤다
        float32       _clearTime{ 0.0f };
        float32       _score{ 0.0f }; ///< 0..100
        float32       _timeScore{ 0.0f };
        float32       _hitScore{ 0.0f };
        float32       _collectScore{ 0.0f };
        int32         _hitCount{ 0 };
        int32         _deathCount{ 0 };
        int32         _secretFound{ 0 };
        int32         _secretTotal{ 0 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class ActionStageRun
     * @brief 스테이지 하나의 진행 상태입니다. 정의는 카탈로그에서 빌려 씁니다.
     */
    REFLECT()
    class SW_KIT_API ActionStageRun
    {
    public:
        REFLECT_BODY();

        ActionStageRun();

        /** @brief 스테이지를 시작합니다. 모르는 스테이지면 false 를 반환합니다. */
        [[nodiscard]] bool start( const ActionPlatformerCatalog& catalog, const hashed_string& stageID );
        /** @brief 처음부터 다시 시작합니다. 목숨, 시간, 수집, 피격을 모두 되돌립니다(게임 오버 뒤 이어하기). */
        void restartStage();
        /** @brief 시간을 흘립니다(진행 중일 때만). */
        void update( float32 deltaTime );

        /**
         * @brief 체크포인트에 닿았음을 알립니다. 지금보다 뒤쪽 체크포인트면 그곳이 새 시작점이 되고, 지닌 수집품이 확정됩니다. 새로 닿았으면 true 를 반환합니다.
         * @param position 그 체크포인트의 부활 자리(세계 좌표) — 체크포인트 기록에 남아 부활 흐름이 읽는다. 자리를 쓰지 않는 쪽은 원점을 준다.
         */
        bool reachCheckpoint( const hashed_string& checkpointID, const float3& position = float3{} );
        /** @brief 비밀 수집품을 줍습니다(아직 확정되지 않습니다). 이 스테이지의 것이고 처음 줍는 것이면 true 를 반환합니다. */
        [[nodiscard]] bool collectSecret( const hashed_string& secretID );
        /** @brief 죽지 않고 맞았음을 알립니다. */
        void registerHit();
        /**
         * @brief 죽었음을 알립니다. 목숨 하나를 잃고, 확정되지 않은 수집품은 다시 놓입니다.
         * @return 되살아날 체크포인트입니다(비어 있으면 스테이지 시작점). 목숨이 다 떨어졌으면 판이 끝나고(Finished) 결과는 Lose 입니다.
         */
        hashed_string die();
        /** @brief 스테이지를 깼음을 알립니다. 지닌 수집품을 확정하고 결과를 계산합니다. 진행 중이 아니면 false 를 반환합니다. */
        [[nodiscard]] bool clearStage();

        /** @brief 지금까지의 결과입니다(깬 뒤면 최종 결과). 점수와 등급은 카탈로그의 등급 규칙으로 계산합니다. */
        ActionStageResult computeResult() const;
        /** @brief 비밀을 찾았는지(확정했거나 지닌 것) 반환합니다. */
        bool isSecretFound( const hashed_string& secretID ) const;

        ActionStageState getState() const { return _state; }
        /** @brief 판의 결과입니다. 끝나기 전에는 Ongoing, 깼으면 Win, 게임 오버면 Lose 입니다. */
        MatchResult getResult() const { return _result; }
        int32       getLives() const { return _lives; }
        float32     getElapsed() const { return _elapsed; }
        /** @brief 지난 마지막 체크포인트의 스테이지 목록 자리입니다(−1 이면 시작점). */
        int32                  getCheckpointIndex() const;
        const CheckpointState& getCheckpoints() const { return _checkpoints; }
        int32                  getSecretCommittedCount() const { return static_cast<int32>( _listSecretCommitted.size() ); }
        int32                  getSecretPendingCount() const { return static_cast<int32>( _listSecretPending.size() ); }
        const ActionStageDef*  getStage() const { return _pStage; }

        /**
         * @brief 스테이지 id, 판 상태와 결과, 경과 시간, 목숨, 체크포인트 기록(`CheckpointState`), 피격, 죽은 수, 확정한 것, 지닌 비밀을 씁니다. 스테이지 정의는 카탈로그의 것이라 id 만 싣습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 스테이지는 연결한 카탈로그에서 id 로 찾습니다. 카탈로그가 없거나, 없는 스테이지, 비밀, 체크포인트이거나, 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 스테이지를 찾을 카탈로그를 빌립니다. 새 객체에 `readState` 하기 전에 연결해야 합니다(`start` 도 연결합니다). */
        void linkCatalog( const ActionPlatformerCatalog& catalog ) { _pCatalog = &catalog; }

    private:
        void commitSecrets();

    private:
        const ActionPlatformerCatalog* _pCatalog;
        const ActionStageDef*          _pStage;
        PROPERTY( RuntimeState )
        vector<hashed_string> _listSecretCommitted{}; ///< 체크포인트나 클리어로 확정된 것. 이 스테이지의 것인지 · 겹치지 않는지는 손 본문이 스테이지를 찾은 뒤 본다
        PROPERTY( RuntimeState )
        vector<hashed_string> _listSecretPending{}; ///< 주웠지만 아직 확정되지 않은 것
        PROPERTY( RuntimeState, Min = 0 )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _lives{ 0 };
        PROPERTY( RuntimeState )
        CheckpointState _checkpoints{}; ///< 지난 체크포인트(앞으로만, 순번은 스테이지 목록 자리)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _hitCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _deathCount{ 0 };
        PROPERTY( RuntimeState )
        ActionStageState _state{ ActionStageState::NotStarted };
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing }; ///< 판이 끝났을 때만 Ongoing 이 아니다(읽기가 어긋난 짝을 거절한다)
    };
} // namespace sw
