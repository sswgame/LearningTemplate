#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"

namespace sw
{
    namespace
    {
        struct ProjectileDefInternal
        {
            /** @brief @p value 에 수정자 하나를 얹습니다. */
            static float32 apply( float32 value, const ShotModifierDef& modifier )
            {
                return modifier._op == ShotModifierOp::Add ? value + modifier._value : value * modifier._value;
            }

            /**
             * @brief 정수 칸에 수정자를 얹고 반올림합니다. 0 아래로 내려가지 않고 int32 끝에서 멈춥니다(무한대 × 0 같은 NaN 은 0).
             * @details 수정자 값에는 상한이 없고 부착물 · 버프가 겹겹이 곱한다 — 실수에서 먼저 잘라 범위 밖 정수 변환을 하지 않는다.
             */
            static int32 applyCount( int32 value, const ShotModifierDef& modifier )
            {
                return MathUtil::roundToIntClamped<int32>( apply( static_cast<float32>( value ), modifier ), 0, MathUtil::kMaxInt32 );
            }

            static void applyModifier( ResolvedShot& inoutShot, const ShotModifierDef& modifier )
            {
                switch ( modifier._field )
                {
                    case ShotField::Damage:
                    {
                        inoutShot._damage = MathUtil::max( 0.0f, apply( inoutShot._damage, modifier ) );
                        break;
                    }
                    case ShotField::Speed:
                    {
                        inoutShot._speed = MathUtil::max( 0.0f, apply( inoutShot._speed, modifier ) );
                        break;
                    }
                    case ShotField::Gravity:
                    {
                        inoutShot._gravityScale = apply( inoutShot._gravityScale, modifier );
                        break;
                    }
                    case ShotField::Drag:
                    {
                        inoutShot._drag = MathUtil::max( 0.0f, apply( inoutShot._drag, modifier ) );
                        break;
                    }
                    case ShotField::Range:
                    {
                        inoutShot._range = MathUtil::max( 0.0f, apply( inoutShot._range, modifier ) );
                        break;
                    }
                    case ShotField::Lifetime:
                    {
                        // 합은 초를 더하고 곱은 배율이다(나노초로 반올림). 0 아래는 "없음" 으로 멈춘다.
                        const Duration applied = modifier._op == ShotModifierOp::Add ? inoutShot._lifetime + Duration::fromSeconds( modifier._value )
                                                                                     : inoutShot._lifetime.scaledBy( modifier._value );
                        inoutShot._lifetime    = applied < Duration::zero() ? Duration::zero() : applied;
                        break;
                    }
                    case ShotField::Radius:
                    {
                        inoutShot._radius = MathUtil::max( 0.0f, apply( inoutShot._radius, modifier ) );
                        break;
                    }
                    case ShotField::Homing:
                    {
                        inoutShot._homingRate = MathUtil::max( 0.0f, apply( inoutShot._homingRate, modifier ) );
                        break;
                    }
                    case ShotField::Pierce:
                    {
                        inoutShot._pierceCount = applyCount( inoutShot._pierceCount, modifier );
                        break;
                    }
                    case ShotField::Bounce:
                    {
                        inoutShot._bounceCount = applyCount( inoutShot._bounceCount, modifier );
                        break;
                    }
                    case ShotField::BlastRadius:
                    {
                        inoutShot._blastRadius = MathUtil::max( 0.0f, apply( inoutShot._blastRadius, modifier ) );
                        break;
                    }
                    case ShotField::HeadshotMultiplier:
                    {
                        inoutShot._headshotMultiplier = MathUtil::max( 0.0f, apply( inoutShot._headshotMultiplier, modifier ) );
                        break;
                    }
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ProjectileDef::ProjectileDef()
        : _tags{}
        , _listHitAction{}
    {
    }

    void ProjectileDef::runHitActions( const vector<ProjectileHitAction>& listHitAction, ActionContext& context )
    {
        for ( const ProjectileHitAction& action : listHitAction )
        {
            if ( action._when.evaluate( context._world ) )
                (void)action._call.invoke( context ); // 즉시 동작이다 — 실패(칸 없음)는 그 문맥에 없는 세계일 뿐이다
        }
    }

    // ------------------------------------------------------------------------------
    // ResolvedShot
    // ------------------------------------------------------------------------------
    ResolvedShot ResolvedShot::resolve( const ProjectileDef& projectile, const vector<ShotModifierDef>& listWeaponModifier, const vector<ShotModifierDef>& listAttachment )
    {
        ResolvedShot shot;
        shot._projectileID       = projectile._id;
        shot._tags               = projectile._tags;
        shot._listHitAction      = projectile._listHitAction;
        shot._tracerColor        = projectile._tracerColor;
        shot._tracerWidth        = projectile._tracerWidth;
        shot._damage             = projectile._damage;
        shot._speed              = projectile._speed;
        shot._gravityScale       = projectile._gravityScale;
        shot._drag               = projectile._drag;
        shot._range              = projectile._range;
        shot._lifetime           = projectile._lifetime;
        shot._radius             = projectile._radius;
        shot._homingRate         = projectile._homingRate;
        shot._restitution        = projectile._restitution;
        shot._blastRadius        = projectile._blastRadius;
        shot._falloffStart       = projectile._falloffStart;
        shot._falloffEnd         = projectile._falloffEnd;
        shot._falloffMinScale    = projectile._falloffMinScale;
        shot._headshotMultiplier = projectile._headshotMultiplier;
        shot._pierceCount        = projectile._pierceCount;
        shot._bounceCount        = projectile._bounceCount;
        // 순서는 한 벌이다: 탄 → 무기 → 부착물. 같은 칸에 곱과 합이 섞이면 적힌 순서가 곧 식이다.
        for ( const ShotModifierDef& modifier : listWeaponModifier )
        {
            ProjectileDefInternal::applyModifier( shot, modifier );
        }
        for ( const ShotModifierDef& modifier : listAttachment )
        {
            ProjectileDefInternal::applyModifier( shot, modifier );
        }
        return shot;
    }

    float32 ResolvedShot::computeFalloffScale( float32 distance ) const
    {
        if ( _falloffEnd <= 0.0f || distance <= _falloffStart )
            return 1.0f;
        if ( distance >= _falloffEnd || _falloffEnd <= _falloffStart )
            return _falloffMinScale;
        const float32 ratio = ( distance - _falloffStart ) / ( _falloffEnd - _falloffStart );
        return 1.0f + ( _falloffMinScale - 1.0f ) * ratio;
    }

    float32 ResolvedShot::computeDamage( float32 distance, bool bHeadshot ) const
    {
        const float32 damage = _damage * computeFalloffScale( distance );
        return bHeadshot ? damage * _headshotMultiplier : damage;
    }

    // ------------------------------------------------------------------------------
    // ProjectileCatalog
    // ------------------------------------------------------------------------------
    XMLElementReadResult ProjectileCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<ProjectileCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ProjectileCatalog::loadProjectile>( "Projectile" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool ProjectileCatalog::loadProjectile( const XMLNode& node, ValidationContext& context )
    {
        // 적지 않은 칸은 ProjectileDef 의 초기값이다. 깨진 값 · 범위 밖 값 · 틀린 식은 그 탄을 넣지 않는 오류다(자르지 않는다).
        auto [projectile, bValid] = XMLFields::readProperties<ProjectileDef>( node, context );
        for ( const TagID& tag : projectile._listTag )
        {
            projectile._tags.addTag( tag );
        }
        bValid = GameDataXML::readChildrenInto( node, "OnHit", projectile._listHitAction, [&]( const XMLNode& actionNode, ProjectileHitAction& outAction )
        {
            auto [text, bTextRead] = XMLFields::readProperties<ProjectileHitActionDef>( actionNode, context );
            return bTextRead && ConditionExpr::compile( text._when, context.getSourceLabel(), outAction._when, GameFlags::makeNameResolver() ) &&
                   GameActionCall::compileText( text._call, context.getSourceLabel(), outAction._call );
        } ) && bValid;
        if ( projectile._id.empty() || bValid == false )
        {
            context.addError( "Projectile.ProjectileInvalidSkipped", "projectile '%#' has invalid fields - skipped", projectile._id.c_str() );
            return false;
        }
        return GameDataXML::addUnique( projectile, context, *this );
    }

} // namespace sw

namespace sw
{
    /** @brief `ProjectileCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Projectiles, ProjectileCatalog, SW_GAME_API, ProjectileCatalog::kAssetType.withLoader( AssetTypeLoader::of<ProjectileCatalog>( MemoryTag::Game ) ) );
} // namespace sw
