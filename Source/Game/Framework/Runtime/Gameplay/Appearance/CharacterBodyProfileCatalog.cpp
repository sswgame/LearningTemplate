#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyProfileCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Reflection/InstancedStruct.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/VFX/VFXEffectDef.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogReadResult.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct BodyProfileInternal
        {
            /** @brief `"u v; u v; …"` 경로를 읽습니다. 점이 둘 미만이거나 숫자가 깨졌으면 false 입니다. */
            static bool readPath( string_view text, vector<float2>& outListPoint )
            {
                bool bValid = true;
                for ( const string_view pointText : InstancedStructText::splitList( text, ';' ) )
                {
                    float32 arrValue[2] = {};
                    uint32  count       = 0;
                    StringUtil::forEachToken( pointText, " ,", [&]( string_view number )
                    {
                        float32 value = 0.0f;
                        if ( count < 2 && StringUtil::parseFloat( number, value ) )
                            arrValue[count] = value;
                        else
                            bValid = false;
                        ++count;
                    } );
                    bValid = bValid && count == 2;
                    outListPoint.push_back( float2{ arrValue[0], arrValue[1] } );
                }
                return bValid && outListPoint.size() >= 2;
            }

            static void readFluid( const XMLNode& node, CharacterBodyProfileDef& inoutProfile, ValidationContext& context, string_view sourceName )
            {
                auto [fluid, bFluidRead] = AppearanceXMLUtil::readProperties<BodyFluidDef>( node, context, sourceName, { "path" } );
                if ( bFluidRead == false )
                    return;
                if ( fluid._effect.empty() == false && fluid._socket.empty() )
                {
                    context.addError( "Appearance.FluidEffectSocket", "%#: body profile '%#' fluid '%#' has an 'effect' but no 'socket' to spawn it at", sourceName, inoutProfile._id.c_str(),
                                      fluid._name.c_str() );
                    return;
                }
                if ( readPath( node.getAttributeText( "path" ), fluid._listPathPoint ) == false )
                {
                    context.addError( "Appearance.FluidPathInvalid", "%#: body profile '%#' fluid '%#' needs a 'path' of two or more 'u v' points separated by ';'", sourceName, inoutProfile._id.c_str(), fluid._name.c_str() );
                    return;
                }
                if ( VectorUtil::containsBy<&BodyFluidDef::_name>( inoutProfile._listFluid, fluid._name ) )
                {
                    context.addError( "Appearance.IDDuplicate", "%#: body profile '%#' repeats fluid '%#'", sourceName, inoutProfile._id.c_str(), fluid._name.c_str() );
                    return;
                }
                inoutProfile._listFluid.push_back( std::move( fluid ) );
            }

            static void readWrinkle( const XMLNode& node, CharacterBodyProfileDef& inoutProfile, ValidationContext& context, string_view sourceName )
            {
                auto [region, bRegionRead] = AppearanceXMLUtil::readProperties<WrinkleRegionDef>( node, context, sourceName );
                if ( bRegionRead == false )
                    return;
                using Element                          = XMLCatalogElement<WrinkleReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&WrinkleReader::readSource>( "Source" ),
                };
                WrinkleReader reader{ region, sourceName };
                (void)XMLCatalogReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{ sourceName, {} } );
                if ( VectorUtil::containsBy<&WrinkleRegionDef::_region>( inoutProfile._listWrinkle, region._region ) )
                    context.addError( "Appearance.IDDuplicate", "%#: body profile '%#' repeats wrinkle region '%#'", sourceName, inoutProfile._id.c_str(), region._region.c_str() );
                else
                    inoutProfile._listWrinkle.push_back( region );
            }

            static void readProfile( const XMLNode& node, CharacterBodyProfileDef& outProfile, ValidationContext& context, string_view sourceName )
            {
                // 부르는 쪽이 손 읽기 칸(id)만 넣은 새 값이라 덮어쓰기로 읽는다. 오류는 보고서에 남는다.
                (void)AppearanceXMLUtil::overlayProperties( node, outProfile, context, sourceName, { "id" } );
                // 동공은 하나다. 두 번 적으면 표가 알린다(뒤의 것이 앞의 것을 말없이 덮지 않게).
                using Element                          = XMLCatalogElement<ProfileReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&ProfileReader::readChannel>( "BodyChannel" ),
                    Element::of<&ProfileReader::readJiggle>( "Jiggle" ),
                    Element::of<&ProfileReader::readActionScale>( "ActionScale" ),
                    Element::of<&ProfileReader::readWrinkle>( "Wrinkle" ),
                    Element::of<&ProfileReader::readPupil>( "Pupil" ).once(),
                    Element::of<&ProfileReader::readFluid>( "Fluid" ),
                };
                ProfileReader reader{ outProfile, sourceName };
                (void)XMLCatalogReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{ sourceName, {} } );
            }

            /** @brief 주름 영역의 `<Source>` 를 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct WrinkleReader
            {
                WrinkleRegionDef& _region;
                string_view       _sourceName;

                bool readSource( const XMLNode& node, ValidationContext& context )
                {
                    auto [source, bSourceRead] = AppearanceXMLUtil::readProperties<WrinkleSourceDef>( node, context, _sourceName );
                    if ( bSourceRead )
                        _region._listSource.push_back( source );
                    return true;
                }
            };

            /** @brief 몸 프로필 하나의 자식을 읽는 쪽입니다. 줄은 늘 true 다(위와 같은 까닭). */
            struct ProfileReader
            {
                CharacterBodyProfileDef& _profile;
                string_view              _sourceName;

                bool readChannel( const XMLNode& node, ValidationContext& context )
                {
                    auto [layer, bLayerRead] = AppearanceXMLUtil::readProperties<BodyChannelLayerDef>( node, context, _sourceName );
                    if ( bLayerRead )
                        _profile._listChannel.push_back( layer );
                    return true;
                }
                bool readJiggle( const XMLNode& node, ValidationContext& context )
                {
                    auto [group, bRead] = AppearanceXMLUtil::readProperties<RigJiggleGroupParams>( node, context, _sourceName );
                    if ( bRead && VectorUtil::containsBy<&RigJiggleGroupParams::_group>( _profile._listJiggle, group._group ) )
                        context.addError( "Appearance.IDDuplicate", "%#: body profile '%#' repeats jiggle group '%#'", _sourceName, _profile._id.c_str(), group._group.c_str() );
                    else if ( bRead )
                        _profile._listJiggle.push_back( group );
                    return true;
                }
                bool readActionScale( const XMLNode& node, ValidationContext& context )
                {
                    auto [scale, bScaleRead] = AppearanceXMLUtil::readProperties<BodyActionScaleDef>( node, context, _sourceName );
                    if ( bScaleRead )
                        _profile._listActionScale.push_back( scale );
                    return true;
                }
                bool readWrinkle( const XMLNode& node, ValidationContext& context )
                {
                    BodyProfileInternal::readWrinkle( node, _profile, context, _sourceName );
                    return true;
                }
                bool readPupil( const XMLNode& node, ValidationContext& context )
                {
                    auto [pupil, bPupilRead] = AppearanceXMLUtil::readProperties<BodyPupilDef>( node, context, _sourceName );
                    _profile._pupil          = std::move( pupil );
                    _profile._bHasPupil      = bPupilRead ? SW_TRUE : SW_FALSE;
                    const bool bInvalidPupil = _profile._pupil._minSize > _profile._pupil._maxSize || _profile._pupil._darkLuminance >= _profile._pupil._brightLuminance;
                    if ( bInvalidPupil )
                        context.addError( "Appearance.PupilRangeInvalid", "%#: body profile '%#' <Pupil> needs minSize <= maxSize and darkLuminance < brightLuminance", _sourceName, _profile._id.c_str() );
                    return true;
                }
                bool readFluid( const XMLNode& node, ValidationContext& context )
                {
                    BodyProfileInternal::readFluid( node, _profile, context, _sourceName );
                    return true;
                }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    float32 BodyPupilDef::computeTargetSize( float32 luminance ) const
    {
        const float32 low  = MathUtil::log( _darkLuminance );
        const float32 high = MathUtil::log( _brightLuminance );
        const float32 t    = MathUtil::saturate( ( MathUtil::log( MathUtil::max( luminance, _darkLuminance ) ) - low ) / ( high - low ) );
        return _maxSize + ( _minSize - _maxSize ) * t;
    }

    float32 BodyPupilDef::advance( float32 current, float32 target, float32 deltaSeconds ) const
    {
        // 좁힘(목표가 더 작음)은 빠르게, 넓힘은 느리게 — 시간 상수 τ 의 지수 접근: 1 − e^(−Δt/τ).
        const float32 timeConstant = target < current ? _constrictSeconds.toSecondsFloat32() : _dilateSeconds.toSecondsFloat32();
        const float32 follow       = 1.0f - MathUtil::exp( -MathUtil::max( deltaSeconds, 0.0f ) / timeConstant );
        return current + ( target - current ) * follow;
    }

    BodyFluidDef::BodyFluidDef()
        : _bStrand{ SW_FALSE }
    {
    }

    float32 BodyFluidDef::computePathLength() const
    {
        float32 length = 0.0f;
        for ( size_t index = 1; index < _listPathPoint.size(); ++index )
        {
            length += ( _listPathPoint[index] - _listPathPoint[index - 1] ).getLength();
        }
        return length;
    }

    float2 BodyFluidDef::samplePath( float32 distance ) const
    {
        if ( _listPathPoint.empty() )
            return float2{};
        float32 remaining = MathUtil::max( distance, 0.0f );
        for ( size_t index = 1; index < _listPathPoint.size(); ++index )
        {
            const float2  segment = _listPathPoint[index] - _listPathPoint[index - 1];
            const float32 length  = segment.getLength();
            if ( remaining <= length && length > 0.0f )
                return _listPathPoint[index - 1] + segment * ( remaining / length );
            remaining -= length;
        }
        return _listPathPoint.back();
    }

    float32 CharacterBodyProfileDef::computeActionScale( const TagContainer& tags ) const
    {
        float32 scale  = 1.0f;
        bool    bFound = false;
        for ( const BodyActionScaleDef& action : _listActionScale )
        {
            if ( tags.hasTag( TagID::request( action._tag.view() ) ) == false )
                continue;
            scale  = bFound ? MathUtil::max( scale, action._scale ) : action._scale;
            bFound = true;
        }
        return scale;
    }

    bool CharacterBodyProfileCatalog::load( const XMLNode& root, ValidationContext& context, string_view sourceName )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, sourceName );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. */
        struct CatalogReader
        {
            CharacterBodyProfileCatalog& _catalog;
            string_view                  _sourceName;

            bool readProfile( const XMLNode& node, ValidationContext& context )
            {
                CharacterBodyProfileDef profile;
                AppearanceXMLUtil::readAttribute( node, "id", Requirement::Required, profile._id, context, _sourceName );
                if ( profile._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                if ( _catalog.findProfile( profile._id ) != nullptr )
                {
                    context.addError( "Appearance.IDDuplicate", "%#: <BodyProfile> has a duplicate id '%#'", _sourceName, profile._id.c_str() );
                    return true;
                }
                BodyProfileInternal::readProfile( node, profile, context, _sourceName );
                _catalog._listProfile.push_back( std::move( profile ) );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readProfile>( "BodyProfile" ),
        };
        CatalogReader reader{ *this, sourceName };
        (void)XMLCatalogReadResult::readChildren( reader, root, context, kArrElement, XMLSourceText{ sourceName, {} } );
        return context.getIssues().size() == errorCountBefore;
    }

    const CharacterBodyProfileDef* CharacterBodyProfileCatalog::findProfile( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&CharacterBodyProfileDef::_id>( _listProfile, id );
    }
} // namespace sw
