#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct WeaponCatalogInternal
        {
            static constexpr float32 kNearlyVerticalY    = 0.99f; ///< 방향의 y 가 이보다 크면 위(+Y) 대신 +X 로 직교 축을 만든다(평행한 두 벡터의 외적은 0)
            static constexpr float32 kDefaultYawRatio    = 0.25f; ///< 패턴이 없는 총의 좌우 반동(위 반동 대비)
            static constexpr float32 kOverheatResumeHeat = 0.3f;  ///< 과열한 총이 다시 쏠 수 있는 열

            /**
             * @brief @p direction 주위의 원뿔(반각 @p coneHalfAngle 라디안) 안에서 고르게 고른 방향입니다. 반각이 0 이면 그대로입니다. 좌표계는 엔진과 같습니다(+Y 위, +Z 앞, 왼손).
             * @details 원뿔 안의 입체각에 고르게 분포한다. cos θ 를 [cos 반각, 1] 에서 고르고 방위각을 [0, 2π) 에서 고른다.
             */
            static float3 applySpread( const float3& direction, float32 coneHalfAngle, DeterministicRandom32& random )
            {
                if ( coneHalfAngle <= 0.0f )
                    return direction;
                // 방향에 직교하는 두 축.
                const float3 helper = MathUtil::abs( direction._y ) < kNearlyVerticalY ? float3{ 0.0f, 1.0f, 0.0f } : float3{ 1.0f, 0.0f, 0.0f };
                float3       axisA  = helper.cross( direction );
                axisA               = axisA * ( 1.0f / MathUtil::max( MathUtil::kEpsilon, axisA.getLength() ) );
                const float3 axisB  = direction.cross( axisA );

                const float32 cosMax   = MathUtil::cos( coneHalfAngle );
                const float32 cosTheta = random.nextRange( cosMax, 1.0f );
                const float32 sinTheta = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f - cosTheta * cosTheta ) );
                const float32 phi      = random.nextRange( 0.0f, 2.0f * MathUtil::kPi );
                return direction * cosTheta + axisA * ( sinTheta * MathUtil::cos( phi ) ) + axisB * ( sinTheta * MathUtil::sin( phi ) );
            }
        };
    } // namespace

    WeaponAttachmentDef::WeaponAttachmentDef()
        : _bAutoZero{ SW_FALSE }
        , _fitsExpr{}
        , _listModifier{}
    {
    }

    bool WeaponAttachmentDef::compileFits( string_view sourceName )
    {
        return ConditionExpr::compile( _fits, sourceName, _fitsExpr, GameFlags::makeNameResolver() );
    }

    WeaponDef::WeaponDef()
        : _bAutomatic{ SW_TRUE }
        , _bTwoHanded{ SW_FALSE }
        , _bChambered{ SW_FALSE }
        , _acceptsExpr{}
        , _listModifier{}
        , _listRecoil{}
        , _listTriggerEffect{}
    {
    }

    GamepadTriggerEffect WeaponDef::getTriggerEffect( GamepadTrigger trigger ) const
    {
        const TriggerEffectDef* const pEffect = VectorUtil::findBy<&TriggerEffectDef::_trigger>( _listTriggerEffect, trigger );
        return pEffect != nullptr ? static_cast<const GamepadTriggerEffect&>( *pEffect ) : GamepadTriggerEffect{};
    }

    bool WeaponDef::compileAccepts( string_view sourceName )
    {
        return ConditionExpr::compile( _accepts, sourceName, _acceptsExpr, GameFlags::makeNameResolver() ); // 탄 태그는 `tag(Ammo.Rifle)` 로 적는다
    }

    bool WeaponDef::isSuppressing( const float3& from, const float3& to, const float3& target ) const
    {
        if ( _suppressRadius <= 0.0f || float3::getDistanceSquared( from, to ) <= MathUtil::kEpsilon )
            return false;
        return float3::getDistanceSquaredToSegment( target, from, to ) <= _suppressRadius * _suppressRadius;
    }

    bool WeaponDef::canAccept( const ProjectileDef& projectile ) const
    {
        GameplayContext context;
        context.set<SubjectTagsSlot>( &projectile._tags );
        return _acceptsExpr.evaluate( context );
    }

    // ------------------------------------------------------------------------------
    // WeaponCatalog
    // ------------------------------------------------------------------------------
    WeaponCatalog::WeaponCatalog()
        : _listAttachment{}
    {
    }

    const WeaponAttachmentDef* WeaponCatalog::findAttachment( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&WeaponAttachmentDef::_id>( _listAttachment, id );
    }

    bool WeaponCatalog::loadAttachment( const XMLNode& node, ValidationContext& context )
    {
        auto [attachment, bValid] = XMLFields::readProperties<WeaponAttachmentDef>( node, context );
        if ( attachment._id.empty() )
            return false;
        bValid                = attachment.compileFits( context.getSourceLabel() ) && bValid;
        bValid                = GameDataXML::readChildrenInto( node, "Modifier", context, attachment._listModifier ) && bValid;
        const bool bDuplicate = findAttachment( attachment._id ) != nullptr;
        if ( bValid == false || bDuplicate )
        {
            context.addError( "Weapon.AttachmentSkipped", "attachment '%#' has invalid fields or a duplicate id - skipped", attachment._id.c_str() );
            return false;
        }
        _listAttachment.push_back( attachment );
        return true;
    }

    XMLElementReadResult WeaponCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<WeaponCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&WeaponCatalog::loadWeapon>( "Weapon" ),
            Element::of<&WeaponCatalog::loadAttachment>( "Attachment" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool WeaponCatalog::loadWeapon( const XMLNode& node, ValidationContext& context )
    {

        // 적지 않은 칸은 WeaponDef 의 초기값이다. 깨진 값 · 범위 밖 값(최소 <= 최대 퍼짐 · 감쇠 시작 <= 끝 — 필드 경계)은 그 무기를 넣지 않는 오류다(자르지 않는다).
        auto [weapon, bValid] = XMLFields::readProperties<WeaponDef>( node, context );
        if ( weapon._id.empty() )
            return false;
        const utf8* const pID = weapon._id.c_str();
        if ( weapon._name.empty() )
            weapon._name = pID;
        bValid = weapon.compileAccepts( context.getSourceLabel() ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Modifier", context, weapon._listModifier ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Recoil", context, weapon._listRecoil ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "TriggerEffect", context, weapon._listTriggerEffect ) && bValid;
        // 방아쇠 하나에 줄 하나다 — 둘이면 어느 쪽이 걸리는지 줄 차례에 달린다
        const size_t effectCount  = weapon._listTriggerEffect.size();
        const bool   bSameTrigger = effectCount == 2 && weapon._listTriggerEffect[0]._trigger == weapon._listTriggerEffect[1]._trigger;
        if ( effectCount > 2 || bSameTrigger )
        {
            context.addError( "Weapon.TriggerEffectRepeated", "weapon '%#' has more than one <TriggerEffect> for the same trigger", pID );
            bValid = false;
        }
        for ( const TriggerEffectDef& effect : weapon._listTriggerEffect )
        {
            // 패드가 아무 힘도 내지 않는 값이다. 끄려면 mode="Off" 로 적는다
            const bool bEmptyRange = effect._mode == GamepadTriggerEffectMode::Weapon && effect._end <= effect._start;
            const bool bNoShake    = effect._mode == GamepadTriggerEffectMode::Vibration && effect._frequency <= 0.0f;
            if ( bEmptyRange || bNoShake )
            {
                context.addError( "Weapon.TriggerEffectInvalid", "무기 '%#' 의 <TriggerEffect> 가 틀렸습니다: Weapon 은 end 가 start 보다 커야 하고 Vibration 은 frequency 가 0 보다 커야 합니다", pID );
                bValid = false;
            }
        }
        if ( bValid == false )
        {
            context.addError( "Weapon.WeaponInvalidFieldsSkipped", "weapon '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( weapon, context, *this );
    }

    bool WeaponCatalog::validateProjectiles( const ProjectileCatalog& projectiles ) const
    {
        bool bComplete = true;
        for ( const WeaponDef& weapon : getAll() )
        {
            const ProjectileDef* pProjectile = projectiles.find( weapon._projectileID.key() );
            if ( pProjectile == nullptr )
            {
                SW_LOG_ERROR_ID( "Weapon.ProjectileUnknown", "weapon '%#' loads projectile '%#', which is not in the projectile catalog", weapon._id.c_str(), weapon._projectileID.c_str() );
                bComplete = false;
                continue;
            }
            if ( weapon.canAccept( *pProjectile ) == false )
            {
                SW_LOG_ERROR_ID( "Weapon.ProjectileNotAccepted", "weapon '%#' loads projectile '%#', which its accepts='%#' refuses", weapon._id.c_str(), weapon._projectileID.c_str(),
                                 weapon._accepts.c_str() );
                bComplete = false;
            }
        }
        return bComplete;
    }

    // ------------------------------------------------------------------------------
    // WeaponState
    // ------------------------------------------------------------------------------
    WeaponState::WeaponState()
        : _def{}
        , _baseDef{}
        , _shot{}
        , _baseProjectile{}
        , _listAttachment{}
        , _bFireSound{ SW_FALSE }
        , _bReloadSound{ SW_FALSE }
        , _bEmptySound{ SW_FALSE }
        , _bOverheated{ SW_FALSE }
        , _bReloadAttempted{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool WeaponState::equip( const WeaponDef& weapon, const ProjectileDef& projectile, int32 reserveAmmo, WorldSeed spreadSeed )
    {
        if ( replaceDefinition( weapon, projectile ) == false )
            return false;
        _random.setSeed( spreadSeed.getValue() );
        _cooldown.clear();
        _reload.clear();
        _recoilWindow.clear();
        _recoilIndex      = 0;
        _reloadLength     = 0.0f;
        _heat             = 0.0f;
        _zeroDistance     = _def._zeroStep;
        _bOverheated      = SW_FALSE;
        _bReloadAttempted = SW_FALSE;
        _currentSpread    = _def._minSpread.radians();
        _magazineAmmo     = _def._magazineSize;
        _reserveAmmo      = MathUtil::clamp( reserveAmmo, 0, _def._maxReserveAmmo );
        discardQueuedSound();
        return true;
    }

    bool WeaponState::replaceDefinition( const WeaponDef& weapon, const ProjectileDef& projectile, const vector<WeaponAttachmentDef>& listAttachment )
    {
        if ( weapon.canAccept( projectile ) == false )
        {
            SW_LOG_ERROR_ID( "Weapon.RefusedProjectile", "weapon '%#' does not accept projectile '%#' (accepts='%#')", weapon._id.c_str(), projectile._id.c_str(), weapon._accepts.c_str() );
            return false;
        }
        _baseDef        = weapon;
        _listAttachment = listAttachment;
        _listAttachmentID.clear();
        for ( const WeaponAttachmentDef& attachment : _listAttachment )
        {
            _listAttachmentID.push_back( attachment._id );
        }
        rebuild( projectile );
        _boundWeaponID = _def._id;
        return true;
    }

    bool WeaponState::loadProjectile( const ProjectileDef& projectile )
    {
        if ( _def.canAccept( projectile ) == false )
        {
            SW_LOG_ERROR_ID( "Weapon.RefusedProjectile", "weapon '%#' does not accept projectile '%#' (accepts='%#')", _def._id.c_str(), projectile._id.c_str(), _def._accepts.c_str() );
            return false;
        }
        rebuild( projectile );
        return true;
    }

    bool WeaponState::attach( const WeaponAttachmentDef& attachment )
    {
        GameplayContext context;
        context.set<SubjectTagsSlot>( &_baseProjectile._tags );
        if ( attachment._fitsExpr.evaluate( context ) == false )
            return false;
        uint32 slotIndex = 0;
        while ( slotIndex < _listAttachment.size() && _listAttachment[slotIndex]._slot != attachment._slot )
        {
            ++slotIndex;
        }
        if ( slotIndex < _listAttachment.size() )
        {
            _listAttachment[slotIndex]   = attachment;
            _listAttachmentID[slotIndex] = attachment._id;
        }
        else
        {
            _listAttachment.push_back( attachment );
            _listAttachmentID.push_back( attachment._id );
        }
        rebuild( ProjectileDef{ _baseProjectile } );
        return true;
    }

    void WeaponState::rebuild( const ProjectileDef& projectile )
    {
        _baseProjectile = projectile;
        _def            = _baseDef;
        vector<ShotModifierDef> listModifier;
        for ( const WeaponAttachmentDef& attachment : _listAttachment )
        {
            _def._minSpread     = _def._minSpread * attachment._spreadScale;
            _def._maxSpread     = _def._maxSpread * attachment._spreadScale;
            _def._spreadPerShot = _def._spreadPerShot * attachment._spreadScale;
            _def._recoilPitch   = _def._recoilPitch * attachment._recoilScale;
            for ( WeaponRecoilStep& step : _def._listRecoil )
            {
                step._pitch = step._pitch * attachment._recoilScale;
                step._yaw   = step._yaw * attachment._recoilScale;
            }
            _def._adsTime         = _def._adsTime.scaledBy( attachment._adsTimeScale );
            _def._reloadTime      = _def._reloadTime.scaledBy( attachment._reloadScale );
            _def._emptyReloadTime = _def._emptyReloadTime.scaledBy( attachment._reloadScale );
            _def._swayAngle       = _def._swayAngle * attachment._swayScale;
            _def._noiseRadius *= attachment._noiseScale;
            _def._restedSwayScale *= attachment._restedSwayScale;
            _def._restedRecoilScale *= attachment._restedRecoilScale;
            _def._magazineSize += attachment._magazineBonus;
            if ( attachment._fireSound.empty() == false )
                _def._fireSound = attachment._fireSound;
            for ( const ShotModifierDef& modifier : attachment._listModifier )
            {
                listModifier.push_back( modifier );
            }
        }
        _shot              = ResolvedShot::resolve( _baseProjectile, _def._listModifier, listModifier );
        _boundProjectileID = _shot._id;
        // 탄창이 작아졌으면(부착물 · 다시 읽은 무기 표) 넘는 탄은 예비탄으로 돌려준다
        const int32 excess = _magazineAmmo - getCapacity();
        if ( excess > 0 )
        {
            _magazineAmmo -= excess;
            addReserveAmmo( excess );
        }
    }

    void WeaponState::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        // 이번 프레임 안에서 준비된 총만 늦은 몫을 든다. 이미 준비돼 있던 총(쉬는 중)은 0 에 머문다 — 쉰 시간을 다음 발로 잇지 않는다.
        _cooldown.update( frameTime );
        _recoilWindow.update( frameTime );
        _currentSpread = MathUtil::max( _def._minSpread, getCurrentSpread() - _def._spreadRecovery * deltaTime ).radians();
        _heat          = MathUtil::max( 0.0f, _heat - _def._coolRate * deltaTime );
        if ( _bOverheated == SW_TRUE && _heat <= WeaponCatalogInternal::kOverheatResumeHeat )
            _bOverheated = SW_FALSE;

        if ( _reload.update( frameTime ) )
            finishReload();
    }

    void WeaponState::finishReload()
    {
        // 예비탄에서 빈 만큼만 옮긴다. 약실에 남은 한 발은 지금 탄창 수로 센다.
        const int32 needed = getCapacity() - _magazineAmmo;
        const int32 moved  = MathUtil::min( needed, _reserveAmmo );
        _magazineAmmo += moved;
        _reserveAmmo -= moved;
        _reload.clear();
        _bReloadAttempted = SW_FALSE;
    }

    WeaponFireResult WeaponState::pullTrigger( const Ray& aim, bool bTriggerJustPressed, WeaponShot& outShot, float32 spreadScale )
    {
        outShot._listRay.clear();
        outShot._spreadAtFire = getCurrentSpread() * spreadScale;
        outShot._recoilPitch  = Radians{};
        outShot._recoilYaw    = Radians{};
        if ( _bOverheated == SW_TRUE )
            return WeaponFireResult::Overheated;
        if ( _reload.isActive() )
            return WeaponFireResult::Reloading;
        if ( _def._bAutomatic == SW_FALSE && bTriggerJustPressed == false )
            return WeaponFireResult::SemiAutoHeld;
        if ( _cooldown.isActive() )
            return WeaponFireResult::Cooling;
        if ( _magazineAmmo <= 0 )
        {
            if ( _reserveAmmo <= 0 )
            {
                if ( bTriggerJustPressed )
                    _bEmptySound = SW_TRUE;
                return WeaponFireResult::OutOfAmmo;
            }
            (void)startReload(); // 빈 탄창으로 당기면 재장전한다(예비탄이 있음을 위에서 봤다)
            return WeaponFireResult::EmptyMagazine;
        }

        --_magazineAmmo;
        _bFireSound = SW_TRUE;
        // 늦은 몫을 다음 간격에서 뺀다(연사가 fps 에 매이지 않는다). 몫은 한 간격까지만 — 한 번 당기면 한 발이다.
        _cooldown.restart( _def._fireInterval );
        const float32 coneHalfAngle = _currentSpread * spreadScale;

        if ( _recoilWindow.isActive() == false )
            _recoilIndex = 0;
        if ( _def._listRecoil.empty() )
        {
            const float32 side   = ( _recoilIndex % 2 ) == 0 ? 1.0f : -1.0f;
            outShot._recoilPitch = _def._recoilPitch;
            outShot._recoilYaw   = _def._recoilPitch * ( WeaponCatalogInternal::kDefaultYawRatio * side );
        }
        else
        {
            const int32             last = static_cast<int32>( _def._listRecoil.size() ) - 1;
            const WeaponRecoilStep& step = _def._listRecoil[static_cast<uint32>( MathUtil::min( _recoilIndex, last ) )];
            outShot._recoilPitch         = step._pitch;
            outShot._recoilYaw           = step._yaw;
        }
        ++_recoilIndex;
        _recoilWindow.start( _def._fireInterval + _def._recoilReset );

        _heat = MathUtil::min( 1.0f, _heat + _def._heatPerShot );
        if ( _heat >= 1.0f )
            _bOverheated = SW_TRUE;

        for ( int32 pelletIndex = 0; pelletIndex < _def._pelletCount; ++pelletIndex )
        {
            Ray ray;
            ray._origin    = aim._origin;
            ray._direction = WeaponCatalogInternal::applySpread( aim._direction, coneHalfAngle, _random );
            outShot._listRay.push_back( ray );
        }
        _currentSpread = MathUtil::min( _def._maxSpread, getCurrentSpread() + _def._spreadPerShot ).radians();
        return WeaponFireResult::Fired;
    }

    bool WeaponState::startReload()
    {
        const bool bCannotReload = _reload.isActive() || _magazineAmmo >= getCapacity() || _reserveAmmo <= 0;
        if ( bCannotReload )
            return false;
        const bool     bEmpty = _magazineAmmo <= 0 && _def._emptyReloadTime > Duration{};
        const Duration length = MathUtil::max( Duration::fromMilliseconds( 1 ), bEmpty ? _def._emptyReloadTime : _def._reloadTime );
        _reload.start( length );
        _reloadLength     = length.toSecondsFloat32();
        _bReloadAttempted = SW_FALSE;
        _bReloadSound     = SW_TRUE;
        return true;
    }

    float32 WeaponState::getReloadProgress() const
    {
        if ( _reload.isActive() == false || _reloadLength <= 0.0f )
            return 0.0f;
        return MathUtil::clamp( 1.0f - _reload.getRemaining() / _reloadLength, 0.0f, 1.0f );
    }

    WeaponReloadResult WeaponState::pressReload()
    {
        if ( _reload.isActive() == false )
            return startReload() ? WeaponReloadResult::Started : WeaponReloadResult::Ignored;
        const bool bNoAttempt = _def._activeReloadEnd <= 0.0f || _bReloadAttempted == SW_TRUE;
        if ( bNoAttempt )
            return WeaponReloadResult::Ignored;
        _bReloadAttempted      = SW_TRUE;
        const float32 progress = getReloadProgress();
        if ( _def._activeReloadBegin <= progress && progress <= _def._activeReloadEnd )
        {
            finishReload();
            return WeaponReloadResult::Perfect;
        }
        // 걸리면 남은 시간과 전체 길이가 함께 늘어 진행 비율이 뒤로 간다
        const float32 penalty = _def._activeReloadPenalty.toSecondsFloat32();
        _reloadLength += penalty;
        _reload.start( Duration::fromSeconds( _reload.getRemaining() + penalty ) );
        return WeaponReloadResult::Jammed;
    }

    bool WeaponState::cycleZero()
    {
        if ( _def._zeroStep <= 0.0f )
            return false;
        const float32 next = _zeroDistance + _def._zeroStep;
        _zeroDistance      = next > _def._zeroMax ? _def._zeroStep : next;
        return true;
    }

    void WeaponState::addReserveAmmo( int32 amount )
    {
        if ( amount > 0 )
            _reserveAmmo = MathUtil::min( _def._maxReserveAmmo, _reserveAmmo + amount );
    }

    void WeaponState::queueSound( GameSoundQueue& inoutQueue, const optional<float3>& position )
    {
        const auto queueEvent = [&]( bool bQueued, const hashed_string& eventName )
        {
            if ( bQueued )
                inoutQueue.queueEvent( eventName, position ); // 빈 소리 칸은 큐가 거른다
        };
        queueEvent( _bFireSound == SW_TRUE, _def._fireSound );
        queueEvent( _bReloadSound == SW_TRUE, _def._reloadSound );
        queueEvent( _bEmptySound == SW_TRUE, _def._emptySound );
        discardQueuedSound();
    }

    void WeaponState::discardQueuedSound()
    {
        _bFireSound   = SW_FALSE;
        _bReloadSound = SW_FALSE;
        _bEmptySound  = SW_FALSE;
    }

    void WeaponState::serializeState( StateIO& io )
    {
        // 탄 수의 범위는 칸의 `PROPERTY( Min )` 이, 난수 · 남은 시간은 값 형식의 코덱(`StateIO::findStateValue`)이, 무기 · 탄 id 는 읽기 검사(`validateRead`)가 지킨다
        io.reflected( *this );
    }

    void WeaponState::validateRead( ValidationContext& context ) const
    {
        // 장전한 탄은 쓰는 쪽이 `loadProjectile` 로 먼저 맞춘다. 다른 무기 · 탄의 상태는 받지 않는다(탄 값이 들어맞지 않는다).
        // 정의가 아직 없으면(빈 id) 읽은 id 만 남는다. 되살린 주인이 그 id 로 `replaceDefinition` 을 부른다.
        // 부착물 id 는 견주지 않는다 — 주인이 읽은 뒤 `getAttachmentIDs` 로 `replaceDefinition` 을 다시 불러 맞춘다(붙인 채 저장한 총을 되살린다).
        const bool bOtherWeapon = _def._id.empty() == false && ( _boundWeaponID != _def._id || _boundProjectileID != _shot._id );
        if ( bOtherWeapon )
            context.addError( "weapon state belongs to another weapon or projectile than the equipped one" );
    }

    // 무기를 칸으로 든 형식의 상태 읽기도 되돌리기 전에 생긴 소리를 버리게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::WeaponState, WeaponState, &sw::WeaponState::discardQueuedSound );

    /** @brief `WeaponCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Weapons, WeaponCatalog, SW_GAME_API, WeaponCatalog::kAssetType.withLoader( AssetTypeLoader::of<WeaponCatalog>( MemoryTag::Game ) ) );
} // namespace sw
