#include "pch.h"

#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    float32 WeatherDef::computeWeight( const hashed_string& season ) const
    {
        if ( _listSeasonWeight.empty() )
            return _weight;
        const WeatherSeasonWeight* const pSeasonWeight = VectorUtil::findBy<&WeatherSeasonWeight::_season>( _listSeasonWeight, season );
        return pSeasonWeight != nullptr ? pSeasonWeight->_weight.value_or( _weight ) : 0.0f;
    }

    WeatherCatalogRootParams::WeatherCatalogRootParams() = default;

    XMLElementReadResult WeatherCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 적지 않은 칸은 칸 선언의 기본값이다. 깨진 값 · 범위 밖 값은 오류다(자르지 않는다). 날씨는 그 원소를, 전환 시간은 표 전체를 넣지 않는다.
        // 빈 카탈로그에 읽는다(`XMLCatalog` 가 새 값에 읽고 통과해야 옮긴다). 그래서 옛 바인딩이 남지 않는다.
        auto [rootParams, bRootParamsRead] = root.readProperties<WeatherCatalogRootParams>( context );
        if ( bRootParamsRead == false )
            return XMLElementReadResult::makeFailed();
        _params                                = rootParams;
        using Element                          = XMLCatalogElement<WeatherCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&WeatherCatalog::loadWeather>( "Weather" ),
            Element::of<&WeatherCatalog::loadMaterialBinding>( "MaterialBinding" ),
            Element::of<&WeatherCatalog::loadSceneBinding>( "SceneBinding" ),
            Element::of<&WeatherCatalog::loadSoundBinding>( "SoundBinding" ),
            Element::of<&WeatherCatalog::loadColorKey>( "ColorKey" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        return validateColorKeys( context ) ? result : XMLElementReadResult::makeFailed();
    }

    bool WeatherCatalog::loadWeather( const XMLNode& node, ValidationContext& context )
    {
        auto [weather, bValid] = XMLFields::readProperties<WeatherDef>( node, context ); // 칸 · 범위는 WeatherDef 의 PROPERTY
        const utf8* pID        = weather._id.c_str();
        if ( bValid && weather._maxDuration < weather._minDuration )
        {
            context.addError( "WeatherState.WeatherDurationOrder", "weather '%#' needs maxDuration >= minDuration", pID );
            bValid = false;
        }
        if ( bValid == false )
        {
            context.addError( "WeatherState.WeatherInvalidFieldsSkipped", "weather '%#' has invalid fields - skipped", pID );
            return false;
        }
        const XMLNode valueNode = node.findChild( "Values" );
        if ( valueNode && weather._values.readAttributes( valueNode, context ) == false )
            return false;
        return GameDataXML::addUnique( weather, context, *this );
    }

    bool WeatherCatalog::loadMaterialBinding( const XMLNode& node, ValidationContext& context )
    {
        auto [binding, bBindingRead] = XMLFields::readProperties<WeatherMaterialBinding>( node, context );
        if ( bBindingRead == false )
            return false;
        if ( _params._materialCollection.empty() )
        {
            context.addError( "WeatherState.MaterialBindingNoCollection", "<MaterialBinding parameter='%#'> needs materialCollection on <WeatherCatalog>",
                              binding._parameter.c_str() );
            return false;
        }
        _listMaterialBinding.push_back( binding );
        return true;
    }

    bool WeatherCatalog::loadSceneBinding( const XMLNode& node, ValidationContext& context )
    {
        auto [binding, bBindingRead] = XMLFields::readProperties<WeatherSceneBinding>( node, context );
        if ( bBindingRead == false )
            return false;
        _listSceneBinding.push_back( binding );
        return true;
    }

    bool WeatherCatalog::loadSoundBinding( const XMLNode& node, ValidationContext& context )
    {
        auto [binding, bBindingRead] = XMLFields::readProperties<WeatherSoundBinding>( node, context );
        if ( bBindingRead == false )
            return false;
        _listSoundBinding.push_back( binding );
        return true;
    }

    bool WeatherCatalog::loadColorKey( const XMLNode& node, ValidationContext& context )
    {
        auto [key, bKeyRead] = XMLFields::readProperties<WeatherColorKey>( node, context );
        if ( bKeyRead == false )
            return false;
        for ( const WeatherColorKey& other : _listColorKey )
        {
            if ( other._weather == key._weather && other._hour == key._hour )
            {
                context.addError( "WeatherState.ColorKeyDuplicate", "<ColorKey hour='%#' weather='%#'> is written twice", key._hour, key._weather.c_str() );
                return false;
            }
        }
        _listColorKey.push_back( key );
        return true;
    }

    bool WeatherCatalog::validateColorKeys( ValidationContext& context ) const
    {
        if ( _listColorKey.empty() )
            return true;
        // 모르는 날씨를 가리키는 키는 참조 표(`data_catalog_references.xml`)가 본다. 여기는 색이 빠진 날씨만 본다.
        const bool bHasCommonKey = VectorUtil::findBy<&WeatherColorKey::_weather>( _listColorKey, hashed_string{} ) != nullptr;
        if ( bHasCommonKey )
            return true;
        bool bValid = true;
        for ( const WeatherDef& weather : getAll() )
        {
            if ( VectorUtil::findBy<&WeatherColorKey::_weather>( _listColorKey, weather._id ) == nullptr )
            {
                context.addError( "WeatherState.ColorKeyMissing", "weather '%#' has no <ColorKey> and there is no common one (without weather)", weather._id.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    WeatherState::WeatherState()
        : _pCatalog{ nullptr }
        , _pCurrent{ nullptr }
        , _pPrevious{ nullptr }
    {
    }

    void WeatherState::initialize( const WeatherCatalog* pCatalog, uint32 seed, const hashed_string& season )
    {
        _pCatalog = pCatalog;
        _random.setSeed( seed );
        _pPrevious         = nullptr;
        _pCurrent          = pickWeather( season, _random, nullptr );
        _remaining         = _pCurrent != nullptr ? pickDuration( *_pCurrent, _random ).toSecondsFloat32() : 0.0f;
        _transitionElapsed = _pCatalog != nullptr ? _pCatalog->getTransitionSeconds().toSecondsFloat32() : 0.0f; // 누적기 _transitionElapsed 가 float 다
    }

    const WeatherDef* WeatherState::pickWeather( const hashed_string& season, DeterministicRandom32& random, const WeatherDef* pExclude ) const
    {
        if ( _pCatalog == nullptr )
            return nullptr;
        float32 total = 0.0f;
        for ( const WeatherDef& weather : _pCatalog->getAll() )
        {
            total += &weather == pExclude ? 0.0f : weather.computeWeight( season );
        }
        if ( total <= 0.0f )
            return pExclude; // 다른 것이 없다 — 그대로 이어간다
        float32 pick = random.nextFloat() * total;
        for ( const WeatherDef& weather : _pCatalog->getAll() )
        {
            const float32 weight = &weather == pExclude ? 0.0f : weather.computeWeight( season );
            if ( pick < weight )
                return &weather;
            pick -= weight;
        }
        return pExclude;
    }

    Duration WeatherState::pickDuration( const WeatherDef& weather, DeterministicRandom32& random ) const
    {
        return Duration::fromSeconds( random.nextRange( weather._minDuration.toSecondsFloat32(), weather._maxDuration.toSecondsFloat32() + MathUtil::kCoarseEpsilon ) ); // 난수 흐름이 float 범위다
    }

    bool WeatherState::update( float32 gameSeconds, const hashed_string& season, bool bHoldWeather )
    {
        if ( MathUtil::isFinite( gameSeconds ) == false || gameSeconds <= 0.0f )
            return false; // NaN 은 아래 비교를 모두 빠져 남은 시간 · 전환 경과를 NaN 으로 만든다
        if ( _pCurrent == nullptr )
        {
            // 시작 계절에 올 날씨가 없었다. 올 수 있는 계절이 되면 전환 없이 시작한다.
            _pCurrent = pickWeather( season, _random, nullptr );
            if ( _pCurrent == nullptr )
                return false;
            _remaining = pickDuration( *_pCurrent, _random ).toSecondsFloat32();
            return true;
        }
        _transitionElapsed += gameSeconds;
        if ( bHoldWeather )
            return false;
        _remaining -= gameSeconds;
        if ( _remaining > 0.0f )
            return false;
        const WeatherDef* pNext    = pickWeather( season, _random, _pCurrent );
        const bool        bChanged = pNext != _pCurrent;
        if ( bChanged )
        {
            _pPrevious         = _pCurrent;
            _pCurrent          = pNext;
            _transitionElapsed = 0.0f;
        }
        _remaining = pickDuration( *_pCurrent, _random ).toSecondsFloat32();
        return bChanged;
    }

    void WeatherState::forceWeather( const hashed_string& weatherID, Duration duration, bool bImmediate )
    {
        const WeatherDef* pWeather = _pCatalog != nullptr ? _pCatalog->find( weatherID ) : nullptr;
        if ( pWeather == nullptr )
            return;
        if ( pWeather != _pCurrent )
        {
            _pPrevious         = _pCurrent;
            _pCurrent          = pWeather;
            _transitionElapsed = bImmediate ? _pCatalog->getTransitionSeconds().toSecondsFloat32() : 0.0f;
        }
        _remaining = duration > Duration::zero() ? duration.toSecondsFloat32() : pickDuration( *pWeather, _random ).toSecondsFloat32();
    }

    void WeatherState::forecast( const hashed_string& season, int32 count, vector<hashed_string>& outListWeather ) const
    {
        outListWeather.clear();
        DeterministicRandom32 random   = _random; // 복사 — 진짜 흐름과 같은 수를 낸다
        const WeatherDef*     pCurrent = _pCurrent;
        for ( int32 index = 0; index < count && pCurrent != nullptr; ++index )
        {
            pCurrent = pickWeather( season, random, pCurrent );
            (void)pickDuration( *pCurrent, random );
            outListWeather.push_back( pCurrent->_id );
        }
    }

    float32 WeatherState::getBlend() const
    {
        const float32 transition = _pCatalog != nullptr ? _pCatalog->getTransitionSeconds().toSecondsFloat32() : 0.0f;
        if ( _pPrevious == nullptr || transition <= 0.0f )
            return 1.0f;
        return MathUtil::saturate( _transitionElapsed / transition );
    }

    float32 WeatherState::computeValue( const hashed_string& name ) const
    {
        const float32 current = _pCurrent != nullptr ? _pCurrent->_values.getValue( name ) : 0.0f;
        if ( _pPrevious == nullptr )
            return current;
        const float32 blend    = getBlend();
        const float32 previous = _pPrevious->_values.getValue( name );
        return previous + ( current - previous ) * blend;
    }

    void WeatherState::serializeState( StateIO& io )
    {
        io.reflected( *this );
        // 리플렉션 밖 값 — 정의는 id 로 싣고 지금 카탈로그에서 다시 찾는다
        hashed_string currentID  = getCurrent();
        hashed_string previousID = getPrevious();
        io.value( currentID );
        io.value( previousID );
        if ( io.isWriting() || io.isOk() == false )
            return;
        _pCurrent  = currentID.empty() || _pCatalog == nullptr ? nullptr : _pCatalog->find( currentID );
        _pPrevious = previousID.empty() || _pCatalog == nullptr ? nullptr : _pCatalog->find( previousID );
        io.validate( ( currentID.empty() || _pCurrent != nullptr ) && ( previousID.empty() || _pPrevious != nullptr ) );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<WeatherCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( WeatherCatalog, WeatherCatalog, SW_GAME_API, WeatherCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<WeatherCatalog>( MemoryTag::Game ) ) );
} // namespace sw
