#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyProfileCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Reflection/InstancedStruct.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/VFX/VFXEffectDef.h"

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
                for ( XMLNode child = node.findChild(); child; child = child.findNextSibling() )
                {
                    if ( child.isNamed( "Source" ) == false )
                    {
                        AppearanceXMLUtil::reportUnknownChild( node, child, context, sourceName );
                        continue;
                    }
                    auto [source, bSourceRead] = AppearanceXMLUtil::readProperties<WrinkleSourceDef>( child, context, sourceName );
                    if ( bSourceRead )
                        region._listSource.push_back( source );
                }
                if ( VectorUtil::containsBy<&WrinkleRegionDef::_region>( inoutProfile._listWrinkle, region._region ) )
                    context.addError( "Appearance.IDDuplicate", "%#: body profile '%#' repeats wrinkle region '%#'", sourceName, inoutProfile._id.c_str(), region._region.c_str() );
                else
                    inoutProfile._listWrinkle.push_back( region );
            }

            static void readProfile( const XMLNode& node, CharacterBodyProfileDef& outProfile, ValidationContext& context, string_view sourceName )
            {
                // 부르는 쪽이 손 읽기 칸(id)만 넣은 새 값이라 덮어쓰기로 읽는다. 오류는 보고서에 남는다.
                (void)AppearanceXMLUtil::overlayProperties( node, outProfile, context, sourceName, { "id" } );
                for ( XMLNode child = node.findChild(); child; child = child.findNextSibling() )
                {
                    const utf8* pName = child.getName();
                    if ( XMLNode::isSameName( pName, "BodyChannel" ) )
                    {
                        auto [layer, bLayerRead] = AppearanceXMLUtil::readProperties<BodyChannelLayerDef>( child, context, sourceName );
                        if ( bLayerRead )
                            outProfile._listChannel.push_back( layer );
                    }
                    else if ( XMLNode::isSameName( pName, "Jiggle" ) )
                    {
                        auto [group, bRead] = AppearanceXMLUtil::readProperties<RigJiggleGroupParams>( child, context, sourceName );
                        if ( bRead && VectorUtil::containsBy<&RigJiggleGroupParams::_group>( outProfile._listJiggle, group._group ) )
                            context.addError( "Appearance.IDDuplicate", "%#: body profile '%#' repeats jiggle group '%#'", sourceName, outProfile._id.c_str(), group._group.c_str() );
                        else if ( bRead )
                            outProfile._listJiggle.push_back( group );
                    }
                    else if ( XMLNode::isSameName( pName, "ActionScale" ) )
                    {
                        auto [scale, bScaleRead] = AppearanceXMLUtil::readProperties<BodyActionScaleDef>( child, context, sourceName );
                        if ( bScaleRead )
                            outProfile._listActionScale.push_back( scale );
                    }
                    else if ( XMLNode::isSameName( pName, "Wrinkle" ) )
                    {
                        readWrinkle( child, outProfile, context, sourceName );
                    }
                    else if ( XMLNode::isSameName( pName, "Pupil" ) )
                    {
                        auto [pupil, bPupilRead] = AppearanceXMLUtil::readProperties<BodyPupilDef>( child, context, sourceName );
                        outProfile._pupil        = std::move( pupil );
                        outProfile._bHasPupil    = bPupilRead ? SW_TRUE : SW_FALSE;
                        const bool bInvalidPupil = outProfile._pupil._minSize > outProfile._pupil._maxSize || outProfile._pupil._darkLuminance >= outProfile._pupil._brightLuminance;
                        if ( bInvalidPupil )
                            context.addError( "Appearance.PupilRangeInvalid", "%#: body profile '%#' <Pupil> needs minSize <= maxSize and darkLuminance < brightLuminance", sourceName, outProfile._id.c_str() );
                    }
                    else if ( XMLNode::isSameName( pName, "Fluid" ) )
                    {
                        readFluid( child, outProfile, context, sourceName );
                    }
                    else
                    {
                        AppearanceXMLUtil::reportUnknownChild( node, child, context, sourceName );
                    }
                }
            }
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
        for ( XMLNode node = root.findChild(); node; node = node.findNextSibling() )
        {
            if ( node.isNamed( "BodyProfile" ) == false )
            {
                AppearanceXMLUtil::reportUnknownChild( root, node, context, sourceName );
                continue;
            }
            CharacterBodyProfileDef profile;
            AppearanceXMLUtil::readAttribute( node, "id", Requirement::Required, profile._id, context, sourceName );
            if ( profile._id.empty() )
                continue; // 빠진 id 는 위 읽기가 보고서에 남겼다
            if ( findProfile( profile._id ) != nullptr )
            {
                context.addError( "Appearance.IDDuplicate", "%#: <BodyProfile> has a duplicate id '%#'", sourceName, profile._id.c_str() );
                continue;
            }
            BodyProfileInternal::readProfile( node, profile, context, sourceName );
            _listProfile.push_back( std::move( profile ) );
        }
        return context.getIssues().size() == errorCountBefore;
    }

    const CharacterBodyProfileDef* CharacterBodyProfileCatalog::findProfile( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&CharacterBodyProfileDef::_id>( _listProfile, id );
    }
} // namespace sw
