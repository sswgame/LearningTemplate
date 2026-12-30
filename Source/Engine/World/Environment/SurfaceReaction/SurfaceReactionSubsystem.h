/**
 * @file SurfaceReactionSubsystem.h
 * @brief 표면 반응 표(`SurfaceTypeDef::_listReaction`)의 줄을 소리 · 효과 · 데칼 · 물결 · 발자국 도장으로 내는 한 곳입니다(`SurfaceReactionSubsystem::play`). 강체 접촉 사건의 줄은 여기서 고릅니다.
 * @details 접촉 사건(`PhysicsContactEvent`)이 두 셰이프의 표면 종류 · 상대 속도 · 충격량을 싣는다. 판정은 상태를 가진 순수 해석기(`RigidBodyReactionResolver`)가 하고,
 *          씬 서브시스템(`SurfaceReactionSubsystem`)은 해석기가 낸 일을 소리 창구 · VFX 풀 · 데칼로 옮긴다(테스트는 해석기를 바로 본다).
 *          - 충돌(Impact): 시작 사건의 충격량이 문턱 이상이고 같은 짝의 지난 충돌에서 반복 억제 시간이 지났으면 한 번 낸다.
 *          - 끌림(Slide) · 구름(Roll): 유지 사건에서 접점의 미끄러짐 속도(접선 성분)와 몸의 접선 속도를 본다. 몸이 가는데 접점이 거의 서 있으면(각속도 × 반경 ≈ 속도) 구름,
 *            아니면 미끄러짐이 문턱 이상일 때 끌림이다. 접촉 하나에 반복 소리 하나를 쥐고(동시 상한), 속도를 소리 파라미터로 넘겨 음량 · 음높이를 움직이고, 끝 사건에 놓는다.
 *            유지 사건은 opt-in 이라 끌림 · 구름을 낼 강체의 `_bNotifyContactStay` 를 켠다(언리얼 bNotifyRigidBodyCollision · Godot contact_monitor 처럼 몸의 깃발).
 *          언리얼 Physical Material + OnComponentHit/Rigid Body 충돌 이벤트, 유니티 OnCollisionEnter/Stay 의 relativeVelocity 로 게임마다 손으로 짜던 일을 데이터 한 벌로 둔다.
 *          - 입수: 물은 물리 바디가 아니라 높이 질의라 접촉 사건이 없다. 물 위에 있던 동적 강체가 수면 아래로 든 순간을 `WaterEntryTracker` 가 물 종류의 시작 사건으로 만들어 같은 해석기에 넣는다.
 *          반응 줄은 두 표면 가운데 A 쪽을 먼저 보고(표 조회 해시 한 번), 그 사건의 줄이 없을 때만 B 쪽을 본다. 문턱 · 억제 · 상한은 `EngineConfig::_rigidBodyReaction` 이다.
 *          발걸음(`SurfaceFootprintSubsystem`) · 탄 맞음 · 몸 맞음(`HitDecalComponent`)은 자기 줄을 고른 뒤 같은 `play` 로 낸다 — 사건마다 다른 것(발 방향 · 데칼을 세우는지 · 시계의 주인)은 인자(`PlayDesc`)다.
 *          보이고 들리는 것뿐이라 전용 서버(`build::kWithClientCode` 가 거짓)는 돌지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /** @brief 해석기가 내는 일의 종류입니다. */
    ENUM()
    enum class SurfaceReactionAction : uint8
    {
        Play = 0,   ///< 한 번 낸다(충돌) — 소리 · 효과 · 데칼
        LoopStart,  ///< 접촉 하나의 반복 소리를 잡는다(끌림 · 구름) — 효과는 이때 한 번
        LoopUpdate, ///< 잡은 반복 소리의 자리 · 속도를 옮긴다
        LoopStop,   ///< 잡은 반복 소리를 놓는다
    };

    /** @brief 해석기가 낸 일 하나입니다. 줄은 표 안을 가리킨다 — 표를 쥔 동안만 쓴다. */
    struct SurfaceReactionRequest
    {
        const SurfaceReactionDef* _pReaction{ nullptr };
        float3                    _point{};
        float3                    _normal{}; ///< 반응을 낸 표면에서 밖을 향하는 법선
        float32                   _speed{ 0.0f };
        SurfaceReactionAction     _action{ SurfaceReactionAction::Play };
        PhysicsBodyPairKey        _pair{};
    };

    /**
     * @class RigidBodyReactionResolver
     * @brief 접촉 사건을 반응 일로 바꾸는 상태 있는 해석기입니다(파일 머리말). 짝마다 지난 충돌 시각과 잡은 반복 소리를 기억한다. 게임 스레드에서만 씁니다.
     */
    REFLECT( DevReflect )
    class SW_API RigidBodyReactionResolver
    {
    public:
        REFLECT_BODY( DevReflect );
        explicit RigidBodyReactionResolver( const RigidBodyReactionSettings& config );

        /**
         * @brief 시각 @p now(초) 의 사건 @p listEvent 를 표 @p table 로 판정해 일을 @p outListRequest 끝에 붙입니다.
         * @details 셰이프가 재질 이름을 적지 않은 쪽(빈 표면)은 @p unnamedSurface 다 — 부르는 쪽이 `SurfaceSample::resolveMaterialName` 으로 구해 광선 표면과 같은 규칙을 쓴다.
         */
        void resolve( span<const PhysicsContactEvent3D> listEvent, const SurfaceTypeCatalog& table, const hashed_string& unnamedSurface, float64 now,
                      vector<SurfaceReactionRequest>& outListRequest );
        /** @brief 2D 사건입니다(점 · 벡터의 z 는 0). 규칙은 3D 와 같습니다. */
        void resolve( span<const PhysicsContactEvent2D> listEvent, const SurfaceTypeCatalog& table, const hashed_string& unnamedSurface, float64 now,
                      vector<SurfaceReactionRequest>& outListRequest );
        /** @brief 잡은 반복 소리를 모두 놓는 일을 붙이고 기억을 비웁니다(표가 바뀌었다 · 씬을 비운다). */
        void releaseAll( vector<SurfaceReactionRequest>& outListRequest );
        /** @brief 지금 잡은 반복 소리 수입니다. */
        uint32 getLoopCount() const { return static_cast<uint32>( _mapLoop.size() ); }
        /** @brief 정책 값입니다. */
        const RigidBodyReactionSettings& getConfig() const { return _config; }

    private:
        /** @brief 억제 시간이 지난 충돌 기억을 지웁니다(`resolve` 머리에서 시각 @p now 로). */
        void removeExpiredImpacts( float64 now );
        /** @brief 두 `resolve` 의 몸통입니다. 사건 형식(`PhysicsContactEvent3D` · `2D`)만 다르고, 정의는 그 둘만 만드는 `.cpp` 에 있다. */
        template <typename TEvent>
        void resolveEvents( span<const TEvent> listEvent, const SurfaceTypeCatalog& table, const hashed_string& unnamedSurface, float64 now,
                            vector<SurfaceReactionRequest>& outListRequest );
        /** @brief 사건 하나를 판정합니다(차원을 지운 값 — `resolve` 가 부른다). */
        void resolveOne( const PhysicsBodyPairKey& pair, PhysicsContactPhase phase, const hashed_string& surfaceA, const hashed_string& surfaceB, const float3& point,
                         const float3& normal, const float3& relativeVelocity, const float3& relativeLinearVelocity, float32 impulse, const SurfaceTypeCatalog& table, float64 now,
                         vector<SurfaceReactionRequest>& outListRequest );
        /** @brief 사건 @p event 의 줄입니다 — A 쪽 종류를 먼저, 없으면 B 쪽. @p outbSideB 는 B 쪽에서 찾았는지입니다. */
        static const SurfaceReactionDef* findReaction( const SurfaceTypeCatalog& table, const hashed_string& surfaceA, const hashed_string& surfaceB, SurfaceEvent event, bool& outbSideB );

    private:
        RigidBodyReactionSettings _config;
        PROPERTY( NoSave )
        unordered_map<PhysicsBodyPairKey, float64>                   _mapLastImpact; ///< 짝 → 지난 충돌 시각(억제 시간이 지나면 `removeExpiredImpacts` 가 지운다)
        unordered_map<PhysicsBodyPairKey, const SurfaceReactionDef*> _mapLoop;       ///< 짝 → 잡은 반복 소리의 줄
    };

    /**
     * @class WaterEntryTracker
     * @brief 동적 강체의 중심이 수면을 위에서 아래로 지난 순간을 충돌 시작 사건으로 바꿉니다(파일 머리말). 게임 스레드에서만 씁니다.
     * @details 지난 호출에서 물 위에 있던 바디만 본다 — 물속에서 생기거나, 물가 옆에서 수면보다 낮게 들어오거나, 물속에서 깨어난 바디는 수면을 치지 않았다.
     *          shortcut: 중심 하나로 본다. 바디보다 얕은 물(웅덩이)은 내지 않는다. 필요해지면 셰이프의 가장 낮은 점으로 바꾼다.
     */
    class SW_API WaterEntryTracker
    {
    public:
        /**
         * @brief 이번 프레임에 @p minSpeed(m/s) 이상으로 내려가며 수면을 지난 바디마다 사건을 @p outListEvent 끝에 붙입니다.
         * @details 표면은 두 쪽 모두 그 물의 종류다(비면 표의 물 종류 — `resolve` 의 이름 없는 표면으로 넘긴다). 강체의 재질을 적으면 충돌 줄 없는 물(용암)이 강체의 부딪힘 소리를 낸다.
         *          충격량은 질량 × 내려가는 속력, 점은 수면, 법선은 위쪽이다.
         */
        void collect( const GameObjectManager& manager, float32 minSpeed, vector<PhysicsContactEvent3D>& outListEvent );
        /** @brief 기억을 비웁니다(씬을 비운다). */
        void clear();

    private:
        unordered_set<uint64> _uniqueAboveWater{};     ///< 지난 호출에서 물 위에 있던 바디(`PhysicsBodyHandle::getPacked`)
        unordered_set<uint64> _uniqueNextAboveWater{}; ///< 이번 호출에서 모으는 집합(용량을 다시 쓴다)
    };

    /**
     * @class SurfaceReactionSubsystem
     * @brief 씬마다 하나 있는 표면 반응 내기입니다(파일 머리말). 강체 접촉의 반응과, 다른 쪽(발걸음 · 탄 맞음)이 고른 줄을 냅니다.
     */
    REFLECT( DevReflect )
    class SW_API SurfaceReactionSubsystem final : public ISceneSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 반응 하나를 낼 자리와 방법입니다(`play`). */
        struct PlayDesc
        {
            float3            _point{};
            float3            _normal{};                ///< 데칼을 세우는 면에서 밖을 향하는 법선
            const GameObject* _pClockSource{ nullptr }; ///< 소리 · 효과가 이 오브젝트의 시계(배속 · 정지)를 따른다. 없으면 월드의 시계다
            uint32            _effectPoolSize{ 0 };     ///< 표의 `_stepEffectPoolSize`
            optional<float32> _footprintYaw{};          ///< 적으면 줄의 발자국 도장을 이 방향(라디안)으로 찍는다
            optional<float3>  _decalPoint{};            ///< 데칼만 `_point` 가 아닌 면에 세울 때의 점(몸에 맞은 탄의 피는 몸 뒤의 면에 튄다)
            float32           _decalAngle{ 0.0f };      ///< 데칼을 법선 둘레로 돌리는 각(라디안) — 같은 자국이 겹쳐 보이지 않게 부르는 쪽이 고른다
            float32           _decalScale{ 1.0f };      ///< 줄의 `_decalSize` 에 곱한다
            bool              _bDecal{ true };          ///< 줄의 데칼을 세우는지
        };

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 접촉을 소리 · 효과 · 데칼로 바꾼다. 다음 틱 상태에 닿지 않는다.
        /** @brief 이 서비스의 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "SurfaceReactionSubsystem", MemoryTag::Scene );

        explicit SurfaceReactionSubsystem( GameObjectManager& manager );
        ~SurfaceReactionSubsystem() override;

        SurfaceReactionSubsystem( const SurfaceReactionSubsystem& )            = delete;
        SurfaceReactionSubsystem& operator=( const SurfaceReactionSubsystem& ) = delete;

        /** @brief 이번 프레임의 물리 접촉 사건(3D · 2D)과 강체의 입수를 판정해 냅니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 잡은 반복 소리를 놓고 기억 · 데칼 목록을 비웁니다. */
        void onSceneCleared() override;

        /**
         * @brief 반응 줄 @p reaction 의 효과 · 소리 · 데칼 · 물결 · 발자국 도장을 @p desc 의 자리에 한 번 냅니다. 발걸음 · 접촉 · 탄 맞음 · 몸 맞음이 함께 쓰고, 반응 데칼은 여기서만 선다.
         * @return 세운 데칼입니다. 줄에 데칼이 없거나 세우지 않았으면 nullptr 입니다.
         */
        GameObject* play( const SurfaceReactionDef& reaction, const PlayDesc& desc );
        /** @brief 지금 잡은 반복 소리 수입니다(감시 값 · 테스트). */
        uint32 getLoopCount() const { return _pResolver != nullptr ? _pResolver->getLoopCount() : 0; }
        /** @brief 이 씬에서 세운 반응 데칼(탄흔 · 충돌 자국 · 피) 수입니다(누적 — 감시 값 `Decal.HitSpawned`). */
        uint32 getDecalSpawnedCount() const { return _decalSpawnedCount; }
        /** @brief 지금 살아 있는 반응 데칼 수입니다 — 수명 · 비로 스스로 사라진 것과 상한으로 지운 것은 빠진다(감시 값 `Decal.HitActive`). */
        uint32 countActiveDecals() const;
        /** @brief 마지막에 세운 반응 데칼입니다(없으면 빈 핸들 — 감시 값 `Decal.HitAngleError`). 사라졌으면 핸들이 풀리지 않는다. */
        GameObjectHandle getLastDecal() const { return _listDecal.empty() ? GameObjectHandle{} : _listDecal.back(); }
        /** @brief 발걸음 밖에서 마지막에 낸 반응 소리의 이벤트 이름입니다(감시 값 `Surface.LastReaction`). 낸 적이 없으면 빈 이름입니다. 발걸음의 것은 `SurfaceFootprintSubsystem` 이 적는다. */
        const hashed_string& getLastReactionSound() const { return _lastReactionSound; }

    private:
        /** @brief 잡은 반복 소리 하나입니다. */
        struct LoopVoice
        {
            HeldEmitterID  _emitter{};
            SoundPlayingID _playing{};
        };

        /** @brief 해석기가 낸 일 하나를 소리 · 효과 · 데칼로 옮깁니다. */
        void apply( const SurfaceReactionRequest& request );
        /**
         * @brief 데칼 프리팹 @p prefabPath 를 @p world 에 세워 이 씬의 반응 데칼로 쥡니다(`play` 만 부른다).
         * @details 동시에 남는 수는 씬 하나에 하나 — `EngineConfig::_rigidBodyReaction._maxDecals` 이고, 넘으면 가장 오래된 것부터 지운다(`addDecalWithLimit`).
         *          엔진 설정이 없는 씬이면 오류를 한 번 남기고 세우지 않는다(폴백 상한 없음).
         * @return 세운 데칼입니다. 세우지 않았으면 nullptr 입니다.
         */
        GameObject* spawnDecal( const string& prefabPath, const float4x4& world );
        /**
         * @brief 데칼 @p decal 을 @p inoutListDecal(오래된 것부터) 끝에 넣습니다. 스스로 사라진(수명 · 비) 핸들을 먼저 빼고, @p maxCount 에 닿아 있으면 가장 오래된 것부터 지운다.
         * @details 상한 규칙의 한 곳이다. 씬 상태 없이 목록과 상한만 받아 테스트가 바로 본다.
         */
        FUNCTION( TestCallable )
        static void addDecalWithLimit( GameObjectManager& manager, vector<GameObjectHandle>& inoutListDecal, GameObjectHandle decal, uint32 maxCount );

    private:
        GameObjectManager&                           _manager;
        unique_ptr<RigidBodyReactionResolver>        _pResolver;         ///< 엔진 설정이 없는 씬(엔진 없이 선 테스트 매니저)은 없고 아무것도 내지 않는다
        SharedAssetRef<SurfaceTypeCatalog>           _tableRef;          ///< 기본 표면 종류 표를 따라가는 참조(처음 받는다 — 프레임마다 경로를 찾지 않는다)
        shared_ptr<const SurfaceTypeCatalog>         _pTable;            ///< 잡은 반복 소리의 줄이 사는 표(`_tableRef` 가 새 판으로 옮기면 소리를 모두 놓고 바꾼다)
        unordered_map<PhysicsBodyPairKey, LoopVoice> _mapVoice;          ///< 짝 → 잡은 반복 소리
        vector<SurfaceReactionRequest>               _listRequest;       ///< 프레임마다 다시 쓰는 일 목록
        WaterEntryTracker                            _waterEntryTracker; ///< 물 위에 있던 강체를 기억한다
        vector<PhysicsContactEvent3D>                _listWaterEntry;    ///< 프레임마다 다시 쓰는 입수 사건
        vector<GameObjectHandle>                     _listDecal;         ///< 세운 반응 데칼(오래된 것부터)
        hashed_string                                _lastReactionSound; ///< 마지막에 낸 반응 소리(씬을 비우면 빈 이름)
        float64                                      _now;               ///< 이 씬의 반응 시계(초)
        uint32                                       _decalSpawnedCount; ///< 세운 반응 데칼 누계(씬을 비우면 0)
    };
} // namespace sw
