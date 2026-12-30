#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterField{};
        template <>
        constexpr PrivateField<&ShooterGameModeComponent::_tracerPool> kShooterField<struct TracerPool>{};
        template <>
        constexpr PrivateField<&ShooterGameModeComponent::_effectPool> kShooterField<struct EffectPool>{};
        template <>
        constexpr PrivateField<&ShooterGameModeComponent::_pacingSeed> kShooterField<struct PacingSeed>{};
        template <>
        constexpr PrivateField<&ShooterGameModeComponent::_listEnemyType> kShooterField<struct EnemyType>{};

        constexpr const utf8* kSpawnElite = "elite"; ///< 개발 명령 `shooter.spawn` 이 정예를 부르는 이름
    } // namespace

    /**
     * @struct ShooterGameModeDevEntries
     * @brief `ShooterGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterGameModeDevEntries final : DevEntryExtension<ShooterGameModeDevEntries, ShooterGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 효과 풀 둘이 지금까지 새로 만든 인스턴스 수입니다(재사용하면 늘지 않는다 — 감시 값). 감시 값만 읽는다(개발 전용 칸의 합, 배포는 0). */
        FUNCTION( Watch = "Shooter.EffectCreatedCount", Tooltip = "Instances the effect pools of the shooter game mode created so far (reuse does not count)" )
        uint64 getEffectCreatedCount() const { return kShooterField<EffectPool>.read( getTarget() ).getCreatedCount().get() + kShooterField<TracerPool>.read( getTarget() ).getCreatedCount().get(); }
        /** @brief 적 종류의 풀들이 지금까지 새로 만든 적 수입니다(쉬던 적을 다시 꺼내면 늘지 않는다). */
        FUNCTION( Watch = "Shooter.EnemyCreatedCount", Tooltip = "Enemies the pools of the enemy types created so far (an enemy taken from rest does not count)" )
        uint64 getEnemyCreatedCount() const { return ReflectedMethod<uint64()>::call( getTarget(), "getPooledCreatedCount" ); }
        FUNCTION( Watch = "Shooter.EliteCount", Tooltip = "Living elite enemies" )
        uint32 getEliteCount() const
        {
            uint32 eliteCount = 0;
            for ( const ShooterGameModeComponent::EnemyView& view : getTarget().getEnemyViews() )
            {
                eliteCount += view._typeIndex == ShooterGameModeComponent::kEliteTypeIndex ? 1u : 0u;
            }
            return eliteCount;
        }
        /**
         * @brief 적 하나를 감독 예산 밖으로 (@p x, @p z)(절대)에 세웁니다(시나리오). 체력 · 속도는 지금 웨이브의 보통 적과 같다.
         * @param type 적 종류의 외형 프리셋 이름, 또는 정예를 부르는 `elite`.
         * @return 네트 클라이언트의 월드이거나 모르는 종류면 false 입니다.
         */
        [[nodiscard]] FUNCTION( DevCommand = "shooter.spawn", Tooltip = "Stand one enemy of the type (appearance preset name, or elite) at x z" )
        bool spawnTypeAt( const hashed_string& type, float32 x, float32 z )
        {
            GameObjectManager* const pManager = getTarget().findMutableManager();
            if ( pManager == nullptr || ReflectedFieldRead::read<bool>( getTarget(), "_bReplica" ) )
                return false;
            optional<uint8> typeIndex;
            if ( type == hashed_string( kSpawnElite ) )
                typeIndex = ShooterGameModeComponent::kEliteTypeIndex;
            for ( uint32 index = 0; index < static_cast<uint32>( kShooterField<EnemyType>.read( getTarget() ).size() ) && typeIndex.has_value() == false; ++index )
            {
                if ( kShooterField<EnemyType>.edit( getTarget() )[index]._preset.key() == type )
                    typeIndex = static_cast<uint8>( index );
            }
            if ( typeIndex.has_value() == false )
                return false;
            return ReflectedMethod<GameObjectHandle( GameObjectManager&, uint8, uint32, const float3&, float32, float32, uint32 )>::call( getTarget(), "standEnemy", *pManager, *typeIndex, static_cast<uint32>( kShooterField<PacingSeed>.read( getTarget() ) ), float3{ x, 0.0f, z }, ReflectedMethod<float32( float32 )>::call( getTarget(), "computeEnemyHealth", 1.0f ), ReflectedMethod<float32()>::call( getTarget(), "computeEnemySpeed" ), 0 ).isValid();
        }
    };
} // namespace sw

#include "ShooterGameModeDevEntries.cpp.gen.inl"
