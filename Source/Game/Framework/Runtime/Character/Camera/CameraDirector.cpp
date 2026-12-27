#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct CameraDirectorInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "CDIR" };
            static constexpr uint32          kLayerMinBytes = 64; ///< 층 하나의 최소 바이트(이름 · 블렌드 · 진행 · 포즈 둘 · 상태)

            /** @brief 포즈의 상태 칸 전부(후처리 · 렌즈 포함)와, 섞기만 채우는 둘째 LUT 짝(저작 칸이 아니라 리플렉션 밖)을 싣는다. 얼린 층은 이 포즈를 그대로 낸다. */
            static void serializePose( StateIO& io, CameraPose& pose )
            {
                io.reflected( pose );
                pose._postProcess._colorGradingLUTBlend.serializeState( io );
                io.value( pose._postProcess._colorGradingLUTBlendWeight );
            }

            static void serializeBlend( StateIO& io, BlendCurveDef& blend )
            {
                io.enumValue( blend._curve, BlendCurve::Custom );
                io.value( blend._duration );
                io.validate( blend._duration >= Duration::zero() );
                io.value( blend._exponent );
                io.value( blend._springFrequency );
                io.value( blend._springDamping );
                io.list( blend._listCustomKey, 8, [&]( BlendCurveKey& key )
                {
                    io.value( key._time );
                    io.value( key._value );
                } );
            }
        };
    } // namespace

    CameraDirector::CameraDirector()
        : _listLayer{}
        , _impulseListener{}
        , _fieldOfViewKickListener{}
        , _listPostProcessOverlay{}
        , _emptyState{}
        , _outputPose{}
        , _userSettings{}
        , _oneTakeBlend{}
        , _pProbe{ nullptr }
        , _bHasPose{ SW_FALSE }
        , _bCutQueued{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool CameraDirector::activatePreset( const CameraPresetCatalog& catalog, const hashed_string& id )
    {
        const CameraPresetDef* pDef = catalog.find( id );
        if ( pDef == nullptr )
            return false;
        const hashed_string fromID = hasActivePreset() ? getActivePresetID() : hashed_string{};
        activatePreset( *pDef, catalog.getBlend( fromID, id ) );
        return true;
    }

    bool CameraDirector::activatePreset( const CameraPresetCatalog& catalog, const hashed_string& id, const BlendCurveDef& blend )
    {
        const CameraPresetDef* pDef = catalog.find( id );
        if ( pDef == nullptr )
            return false;
        activatePreset( *pDef, blend );
        return true;
    }

    void CameraDirector::activatePreset( const CameraPresetDef& def, const BlendCurveDef& blend )
    {
        Layer layer;
        layer._def    = def;
        layer._blend  = blend;
        layer._bFresh = SW_TRUE;
        if ( blend.isCut() && _oneTakeBlend > Duration::zero() )
        {
            layer._blend._curve    = BlendCurve::SmoothStep;
            layer._blend._duration = _oneTakeBlend;
        }
        // 낸 포즈가 없으면(처음) 섞을 화면이 없다 — 컷과 같이 바로 붙는다. 컷은 스택을 비운다.
        const bool bCut = _bHasPose == SW_FALSE || layer._blend.isCut();
        if ( bCut )
        {
            if ( _bHasPose == SW_TRUE )
                _bCutQueued = SW_TRUE;
            _listLayer.clear();
            layer._weight = 1.0f;
            _listLayer.push_back( layer );
            return;
        }
        // 스택이 비었는데 화면은 있다(복원 실패 뒤) — 지금 화면을 고정 층으로 깔고 거기서 섞는다.
        if ( _listLayer.empty() )
            _listLayer.push_back( makeFrozenLayer( _outputPose ) );
        layer._weight = 0.0f;
        _listLayer.push_back( layer );
        collapseOverflow();
    }

    void CameraDirector::refreshActivePreset( const CameraPresetDef& def )
    {
        if ( _listLayer.empty() == false )
            _listLayer.back()._def = def;
    }

    void CameraDirector::blendFromPose( const CameraPose& from, const BlendCurveDef& blend )
    {
        if ( hasActivePreset() == false )
            return;
        Layer top = _listLayer.back();
        _listLayer.clear();
        top._elapsed = 0.0f;
        if ( blend.isCut() )
        {
            top._weight = 1.0f;
            _listLayer.push_back( top );
            return;
        }
        top._blend  = blend;
        top._weight = 0.0f;
        _listLayer.push_back( makeFrozenLayer( from ) );
        _listLayer.push_back( top );
        // 화면은 이미 @p from 이다 — 다음 프레임부터 거기서 섞는다(처음 켠 프리셋처럼 바로 붙지 않게).
        _outputPose = from;
        _bHasPose   = SW_TRUE;
    }

    void CameraDirector::applyInput( const CameraModeInput& input, float32 deltaTime )
    {
        if ( hasActivePreset() )
            CameraModeState::applyInput( _listLayer.back()._def, input, deltaTime, _listLayer.back()._state );
    }

    CameraDirector::Layer CameraDirector::makeFrozenLayer( const CameraPose& pose )
    {
        Layer layer;
        layer._def._id    = hashed_string{};
        layer._pose       = pose;
        layer._dampedPose = pose;
        layer._bFrozen    = SW_TRUE;
        layer._weight     = 1.0f;
        return layer;
    }

    void CameraDirector::collapseOverflow()
    {
        while ( _listLayer.size() > kMaxLayerCount )
        {
            const Layer& bottom = _listLayer[0];
            const Layer& above  = _listLayer[1];
            // 아직 한 번도 풀지 않은 층(같은 프레임에 켰다 다시 바꾼 것)은 가중치 0 이라 섞인 화면에 없다 — 그냥 뺀다.
            if ( above._bFresh == SW_TRUE )
            {
                VectorUtil::removeAt( _listLayer, 1 );
                continue;
            }
            const Layer merged = makeFrozenLayer( CameraPose::blend( bottom._pose, above._pose, above._weight ) );
            _listLayer.erase( _listLayer.begin(), _listLayer.begin() + 2 );
            _listLayer.insert( _listLayer.begin(), merged );
        }
    }

    void CameraDirector::evaluateLayer( Layer& inoutLayer, float32 deltaTime, const CameraTarget& target ) const
    {
        if ( inoutLayer._bFrozen == SW_TRUE )
            return;
        const CameraPresetDef& def       = inoutLayer._def;
        const CameraPose       evaluated = _userSettings.applyFieldOfView( def._view._mode, CameraModeState::evaluate( def, target, deltaTime, inoutLayer._state, _pProbe ) );
        inoutLayer._dampedPose           = inoutLayer._bFresh == SW_TRUE ? evaluated : CameraPose::damp( inoutLayer._dampedPose, evaluated, def._damping, deltaTime );
        inoutLayer._bFresh               = SW_FALSE;
        CameraShakeOffset shake          = def._noise.computeOffset( inoutLayer._state._time ) * _userSettings._shakeScale;
        if ( _userSettings._bHeadBob )
            shake += CameraModeState::computeHeadBob( def._headBob, target._focus, deltaTime, inoutLayer._state );
        inoutLayer._pose = CameraPose::applyShake( inoutLayer._dampedPose, shake );
    }

    const CameraPose& CameraDirector::step( float32 deltaTime, const CameraTarget& target )
    {
        if ( _listLayer.empty() )
            return _outputPose;
        const float32 elapsed = MathUtil::max( 0.0f, deltaTime );
        for ( Layer& layer : _listLayer )
        {
            evaluateLayer( layer, elapsed, target );
        }

        // 아래에서 위로 섞는다. 다 섞인 층(가중치 1)이 있으면 그 아래는 화면에 없으므로 버린다.
        CameraPose blended        = _listLayer[0]._pose;
        size_t     completedIndex = 0;
        for ( size_t index = 1; index < _listLayer.size(); ++index )
        {
            Layer& layer = _listLayer[index];
            layer._elapsed += elapsed;
            const float32 normalizedTime = layer._blend.computeNormalizedTime( layer._elapsed );
            layer._weight                = normalizedTime >= 1.0f ? 1.0f : layer._blend.evaluateWeight( normalizedTime );
            blended                      = CameraPose::blend( blended, layer._pose, layer._weight );
            if ( normalizedTime >= 1.0f )
                completedIndex = index;
        }
        if ( completedIndex > 0 )
            _listLayer.erase( _listLayer.begin(), _listLayer.begin() + static_cast<ptrdiff_t>( completedIndex ) );
        _bHasPose = SW_TRUE;

        // 충격은 섞인 포즈 위에 마지막으로 — 블렌드가 흔들림을 고정해 출발점에 싣지 않게.
        _impulseListener.step( elapsed );
        _outputPose = _impulseListener.isActive() ? CameraPose::applyShake( blended, _impulseListener.computeOffset( blended._position ) * _userSettings._shakeScale ) : blended;
        // 시야각 킥도 섞인 포즈 위에 — 블렌드 출발점에 킥이 고정되지 않게.
        _fieldOfViewKickListener.step( elapsed );
        if ( _fieldOfViewKickListener.isActive() )
            _outputPose = _fieldOfViewKickListener.applyToPose( _outputPose );
        // 후처리 덧칠도 섞인 포즈 위에 — 프리셋 블렌드가 덧칠을 출발점에 싣지 않게.
        for ( const PostProcessOverlay& overlay : _listPostProcessOverlay )
        {
            // 볼륨 섞기 규칙 — 후처리 머티리얼은 더하기만 한다. 포즈 블렌드(`blend`)는 덧칠에 없는 머티리얼(앞 덧칠 · 프리셋의 것)을 지운다.
            PostProcessSettings::blendOverrides( _outputPose._postProcess, overlay._values, PostProcessOverrides::makeAll(), overlay._weight );
        }
        return _outputPose;
    }

    void CameraDirector::setPostProcessOverlay( const ComponentHandle& source, const PostProcessSettings& values, float32 weight )
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&PostProcessOverlay::_source>( _listPostProcessOverlay, source );
        if ( weight <= 0.0f )
        {
            if ( index.has_value() )
                VectorUtil::removeAt( _listPostProcessOverlay, *index );
            return;
        }
        const PostProcessOverlay overlay{ source, values, MathUtil::min( weight, 1.0f ) };
        if ( index.has_value() )
            _listPostProcessOverlay[*index] = overlay;
        else
            _listPostProcessOverlay.push_back( overlay );
    }

    const CameraPresetDef& CameraDirector::getActivePreset() const
    {
        static const CameraPresetDef s_emptyPreset{};
        return _listLayer.empty() ? s_emptyPreset : _listLayer.back()._def;
    }

    float32 CameraDirector::getBlendWeight() const
    {
        return _listLayer.size() > 1 ? _listLayer.back()._weight : 1.0f;
    }

    CameraModeState& CameraDirector::getModeState()
    {
        return _listLayer.empty() ? _emptyState : _listLayer.back()._state;
    }

    const CameraModeState& CameraDirector::getModeState() const
    {
        return _listLayer.empty() ? _emptyState : _listLayer.back()._state;
    }

    void CameraDirector::applyWorldOffset( const float3& delta )
    {
        for ( Layer& layer : _listLayer )
        {
            layer._state._previousFocus += delta;
            layer._state._bobPreviousFocus += delta;
            layer._dampedPose._position += delta;
            layer._pose._position += delta;
        }
        _outputPose._position += delta;
        _impulseListener.applyWorldOffset( delta );
    }

    void CameraDirector::onTargetTeleported( TeleportType type )
    {
        const bool bRestart = type == TeleportType::ResetPhysics;
        // 앞 프리셋에서 섞던 중이면 지난 자리의 화면과 섞이지 않게 새 프리셋만 남긴다.
        if ( bRestart && _listLayer.size() > 1 )
        {
            VectorUtil::keepLast( _listLayer, 1 );
            _listLayer.back()._weight = 1.0f;
        }
        for ( Layer& layer : _listLayer )
        {
            CameraModeState& state   = layer._state;
            state._bHasPreviousFocus = SW_FALSE;
            state._bHasBobFocus      = SW_FALSE;
            if ( bRestart == false )
                continue;
            state._lookAhead = float3{};
            state._bAimValid = SW_FALSE;
            state._armLength = CameraModeState{}._armLength;
            layer._bFresh    = SW_TRUE;
            if ( layer._def._view._mode != CameraPresetMode::Fixed && _bHasPose == SW_TRUE )
                _bCutQueued = SW_TRUE;
        }
    }

    void CameraDirector::onTargetTraversedLink( const SceneLinkTransform& link )
    {
        const auto mapPose = [&link]( CameraPose& pose )
        {
            pose._position = link.transformPoint( pose._position );
            pose._rotation = link.transformRotation( pose._rotation );
        };
        const float32 turnedYaw   = link.transformYaw( 0.0f );
        bool          bMoveOutput = false;
        for ( Layer& layer : _listLayer )
        {
            CameraModeState& state  = layer._state;
            state._previousFocus    = link.transformPoint( state._previousFocus );
            state._bobPreviousFocus = link.transformPoint( state._bobPreviousFocus );
            state._lookAhead        = link.transformDirection( state._lookAhead );
            bMoveOutput             = false;
            switch ( layer._def._view._mode )
            {
                case CameraPresetMode::Fixed:
                {
                    break;
                }
                case CameraPresetMode::Orbit:
                {
                    state._yawOffset = MathUtil::wrapAngle( state._yawOffset + turnedYaw );
                    state._aimYaw    = MathUtil::wrapAngle( state._aimYaw + turnedYaw );
                    state._panOffset = link.transformDirection( state._panOffset );
                    mapPose( layer._dampedPose );
                    mapPose( layer._pose );
                    bMoveOutput = true;
                    break;
                }
                case CameraPresetMode::FirstPerson:
                case CameraPresetMode::ThirdPerson:
                case CameraPresetMode::Follow:
                {
                    state._aimYaw = MathUtil::wrapAngle( state._aimYaw + turnedYaw );
                    mapPose( layer._dampedPose );
                    mapPose( layer._pose );
                    bMoveOutput = true;
                    break;
                }
                case CameraPresetMode::OrthoTopDown:
                case CameraPresetMode::FollowXY:
                case CameraPresetMode::Dolly:
                {
                    layer._bFresh = SW_TRUE;
                    if ( _bHasPose == SW_TRUE )
                        _bCutQueued = SW_TRUE;
                    break;
                }
            }
        }
        // 낸 포즈는 맨 위 층이 움직이는 모드일 때만 옮긴다.
        if ( bMoveOutput )
            mapPose( _outputPose );
    }

    bool CameraDirector::consumeCut()
    {
        const bool bCut = _bCutQueued == SW_TRUE;
        _bCutQueued     = SW_FALSE;
        return bCut;
    }

    void CameraDirector::serializeState( StateIO& io, const CameraPresetCatalog* pCatalog )
    {
        using Internal = CameraDirectorInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        uint8      bHasPose   = _bHasPose;
        CameraPose outputPose = _outputPose;
        io.value( bHasPose );
        Internal::serializePose( io, outputPose );
        uint32 layerCount = static_cast<uint32>( _listLayer.size() );
        io.count( Internal::kLayerMinBytes, layerCount );
        if ( io.validate( layerCount <= kMaxLayerCount ) == false )
            return;
        // 읽기는 임시에 다 받고 끝까지 맞을 때만 바꾼다 — 반쯤 읽은 스택을 남기지 않는다.
        vector<Layer> listRestoredLayer;
        if ( io.isReading() )
            listRestoredLayer.resize( layerCount );
        for ( Layer& layer : io.isWriting() ? _listLayer : listRestoredLayer )
        {
            hashed_string id = layer._def._id;
            io.value( id );
            io.value( layer._bFrozen );
            Internal::serializeBlend( io, layer._blend );
            io.value( layer._elapsed );
            io.value( layer._weight );
            Internal::serializePose( io, layer._dampedPose );
            Internal::serializePose( io, layer._pose );
            io.reflected( layer._state ); // RuntimeState 칸 전부(암 길이 · 조준 · look-ahead · 흔들림 위상)
            if ( io.isOk() == false )
                return;
            if ( io.isWriting() )
                continue;
            layer._bFresh               = SW_FALSE;
            const CameraPresetDef* pDef = layer._bFrozen == SW_TRUE ? nullptr : pCatalog->find( id );
            if ( pDef != nullptr )
            {
                layer._def = *pDef;
            }
            else
            {
                // 카탈로그 밖의 프리셋(코드로 만든 것)은 다시 풀 수 없다 — 마지막 포즈로 고정해 화면을 지킨다.
                layer._def._id = id;
                layer._bFrozen = SW_TRUE;
            }
        }
        if ( io.isWriting() )
            return;
        _listLayer  = std::move( listRestoredLayer );
        _outputPose = std::move( outputPose );
        _bHasPose   = bHasPose == SW_TRUE ? SW_TRUE : SW_FALSE;
        _bCutQueued = SW_FALSE;
        _impulseListener.clear();
        _fieldOfViewKickListener.clear();
    }

} // namespace sw
