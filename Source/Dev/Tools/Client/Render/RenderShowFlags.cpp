#include "pch.h"

#include "Dev/Tools/Client/Render/RenderShowFlags.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    /** @brief `-gv_hiddenShowFlags=LocalShadows,Fog`: 끌 표시 플래그의 이름입니다. 비우면 모두 켠다. 이름은 이 파일의 표(`kArrFlag`)에 있다. */
    SW_TEST_GLOBAL_VARIABLE( GlobalString, gv_hiddenShowFlags, "", "끌 렌더 표시 플래그 이름 (쉼표로 여럿, 비면 모두 켬 — 이름은 씬 뷰 표시 바의 필터 단추 목록, 틀리면 오류 로그가 늘어놓는다)" );

    namespace
    {
        struct RenderShowFlagsInternal
        {
            /** @brief 표시 플래그 하나입니다. 패킷 값으로 끄는 항목은 `_pHideInPacket`, 패스를 빼야 꺼지는 항목은 `_pIsHiddenPass` 를 적는다(없는 쪽은 nullptr). */
            struct FlagInfo
            {
                const utf8* _pName;
                void ( *_pHideInPacket )( RenderFramePacket& inoutPacket );
                bool ( *_pIsHiddenPass )( const RenderPassTypeInfo& type );
            };

            /// @brief 프로브 버퍼에 없는 원소 번호입니다. 셰이더는 범위 밖을 0 으로 읽는다(lighting.hlsli `LightProbe::readElement`). 단계 번호를 더해도 uint32 를 넘지 않는다.
            static constexpr float32 kMissingProbeElement = 1.0e9f;

            template <typename TCallback>
            static void forEachView( RenderFramePacket& inoutPacket, TCallback&& callback )
            {
                callback( inoutPacket._mainView );
                for ( RenderViewRequest& view : inoutPacket._listView )
                {
                    callback( view._settings );
                }
            }

            /** @brief 방향광(@p bDirectional) 또는 점광 · 스폿이 그림자 맵과 접촉 그림자를 받지 않게 합니다. */
            static void hideLightShadows( RenderFramePacket& inoutPacket, bool bDirectional )
            {
                for ( GPULight& light : inoutPacket._listLight )
                {
                    const uint32 lightType = light.getLightType();
                    const bool   bMatches  = bDirectional ? lightType == shaderslot::kLightTypeDirectional : LightTypeTable::hasFeature( lightType, LightFeatureFlags::LocalShadow );
                    if ( bMatches == false )
                        continue;
                    light._params._x = 0.0f;
                    light._extra._y  = 0.0f;
                }
                // 채널은 앞에서부터 찬다. 남은 빛에 다시 나눠야 `hasContactShadows` 가 맞는다.
                FrameShadowData::populateContactShadows( inoutPacket._listLight, inoutPacket._shadow );
            }

            static void hideDirectionalShadows( RenderFramePacket& inoutPacket )
            {
                hideLightShadows( inoutPacket, true );
                // 그림자를 드리우는 방향광이 없는 장면과 같은 배치다(`FrameShadowData::populateFrame`). 가상 그림자도 이 배치를 보고 페이지를 그리지 않는다.
                FrameShadowData& shadow = inoutPacket._shadow;
                shadow._layout          = FrameShadowData::AtlasLayout::make( shadow._layout.getAtlasResolution(), 1u );
                shadow._mainView        = FrameShadowData::makeUnshadowedView( shadow._layout );
                for ( RenderViewRequest& view : inoutPacket._listView )
                {
                    view._shadow = shadow._mainView;
                }
            }

            static void hideLocalShadows( RenderFramePacket& inoutPacket )
            {
                hideLightShadows( inoutPacket, false );
                inoutPacket._shadow._listLocalTile.clear();
                inoutPacket._shadow._listTileElement.clear();
                inoutPacket._shadow._listLocalBound.clear();
            }

            /** @brief 하늘에서 오는 확산 환경광(스카이 라이트 SH9)과, 하늘이 없는 장면의 앰비언트 색을 끕니다. 프로브 볼륨의 간접광은 남는다. */
            static void hideSkyAmbient( RenderFramePacket& inoutPacket )
            {
                for ( float4& element : inoutPacket._skyLight._arrAmbient )
                {
                    element = float4{};
                }
                inoutPacket._lightColorAmbient._w = 0.0f;
            }

            /** @brief 반사 프로브 · 스카이 라이트 반사 · 화면 공간 반사를 끕니다. */
            static void hideReflections( RenderFramePacket& inoutPacket )
            {
                for ( GPULight& element : inoutPacket._listLight )
                {
                    // 원소를 지우면 다른 원소가 가리키는 번호가 밀린다. 해상도 0 인 프로브는 셰이더가 건너뛴다.
                    if ( element.getLightType() == shaderslot::kLightTypeReflectionProbe )
                        element._params._x = 0.0f;
                }
                // 스카이 라이트를 통째로 비우면 확산도 앰비언트 색으로 바뀐다. 반사 텍셀만 없는 자리를 가리키게 한다(한 변 1, 단계 2 — 셰이더가 요구하는 가장 작은 값).
                if ( inoutPacket._skyLight._location._y > 0.0f )
                    inoutPacket._skyLight._location = float4{ 1.0f, 2.0f, kMissingProbeElement, 0.0f };
                forEachView( inoutPacket, []( RenderViewSettings& settings )
                { settings._postProcess._screenSpaceReflectionIntensity = 0.0f; } );
            }

            /** @brief 화면 공간 가림 패스(SSAO · GTAO)입니다. 빠지면 읽는 쪽이 가림 없음으로 읽는다. 머티리얼이 준 가림은 남는다. */
            static bool isAmbientOcclusionPass( const RenderPassTypeInfo& type ) { return type.hasRule( RenderPassRule::AmbientOcclusionNormalSource ); }

            /** @brief 높이 · 거리 · 볼륨 안개와 지역 안개를 끕니다. 대기 모드 하늘의 공중 원근은 하늘의 일부라 남는다. */
            static void hideFog( RenderFramePacket& inoutPacket )
            {
                inoutPacket._bHasFog = SW_FALSE;
                inoutPacket._listLocalFogVolume.clear();
                inoutPacket._listSmokeHole.clear();
            }

            /** @brief 뷰의 후처리(`RenderViewSettings::_bPostProcess`)를 끕니다. 후처리에 딸린 SSAO · 화면 공간 반사 · TAA 도 함께 빠지고 톤맵은 남는다. */
            static void hidePostProcess( RenderFramePacket& inoutPacket )
            {
                forEachView( inoutPacket, []( RenderViewSettings& settings )
                { settings._bPostProcess = SW_FALSE; } );
            }

            /// @brief 표시 플래그의 표입니다. 항목을 더할 때는 여기에 한 줄을 더한다.
            static constexpr FlagInfo kArrFlag[] = {
                {"DirectionalShadows", &hideDirectionalShadows,                 nullptr},
                {      "LocalShadows",       &hideLocalShadows,                 nullptr},
                {        "SkyAmbient",         &hideSkyAmbient,                 nullptr},
                {       "Reflections",        &hideReflections,                 nullptr},
                {  "AmbientOcclusion",                 nullptr, &isAmbientOcclusionPass},
                {               "Fog",                &hideFog,                 nullptr},
                {       "PostProcess",        &hidePostProcess,                 nullptr},
            };
            static constexpr uint32 kFlagCount = static_cast<uint32>( std::size( kArrFlag ) );
            static_assert( kFlagCount <= 32u, "꺼진 항목은 uint32 비트로 센다" );
        };
    } // namespace

    uint32 RenderShowFlags::getCount()
    {
        return RenderShowFlagsInternal::kFlagCount;
    }

    const utf8* RenderShowFlags::getName( uint32 index )
    {
        SW_ASSERT( index < getCount() );
        return RenderShowFlagsInternal::kArrFlag[index]._pName;
    }

    uint32 RenderShowFlags::parseHiddenMask()
    {
        if ( gv_hiddenShowFlags.isEmpty() )
            return 0u;
        uint32       hiddenMask = 0u;
        const string hiddenText = gv_hiddenShowFlags.get();
        StringUtil::forEachToken( hiddenText, ", ", [&hiddenMask]( string_view token )
        {
            for ( uint32 index = 0; index < getCount(); ++index )
            {
                if ( token == getName( index ) )
                {
                    hiddenMask |= 1u << index;
                    return;
                }
            }
            string knownNames;
            StringUtil::appendJoined( knownNames, RenderShowFlagsInternal::kArrFlag, ", ", []( const RenderShowFlagsInternal::FlagInfo& flag )
            { return flag._pName; } );
            SW_LOG_ERROR_ONCE_ID( "RenderShowFlags.UnknownFlag", "gv_hiddenShowFlags 의 '%#' 은 표시 플래그 이름이 아닙니다. 있는 이름: %#", token, knownNames );
        } );
        return hiddenMask;
    }

    void RenderShowFlags::setShown( uint32 index, bool bShown )
    {
        SW_ASSERT( index < getCount() );
        const uint32 flagBit    = 1u << index;
        const uint32 hiddenMask = bShown ? parseHiddenMask() & ~flagBit : parseHiddenMask() | flagBit;
        string       hiddenText;
        for ( uint32 flagIndex = 0; flagIndex < getCount(); ++flagIndex )
        {
            if ( ( hiddenMask & ( 1u << flagIndex ) ) == 0u )
                continue;
            if ( hiddenText.empty() == false )
                hiddenText += ',';
            hiddenText += getName( flagIndex );
        }
        gv_hiddenShowFlags.set( hiddenText );
    }

    void RenderShowFlags::applyToPacket( RenderFramePacket& inoutPacket )
    {
        const uint32 hiddenMask = parseHiddenMask();
        for ( uint32 index = 0; index < getCount(); ++index )
        {
            const RenderShowFlagsInternal::FlagInfo& flag = RenderShowFlagsInternal::kArrFlag[index];
            if ( ( hiddenMask & ( 1u << index ) ) != 0u && flag._pHideInPacket != nullptr )
                flag._pHideInPacket( inoutPacket );
        }
    }

    bool RenderShowFlags::isPassHidden( const RenderPassTypeInfo& type )
    {
        const uint32 hiddenMask = parseHiddenMask();
        for ( uint32 index = 0; index < getCount(); ++index )
        {
            const RenderShowFlagsInternal::FlagInfo& flag = RenderShowFlagsInternal::kArrFlag[index];
            if ( ( hiddenMask & ( 1u << index ) ) == 0u || flag._pIsHiddenPass == nullptr )
                continue;
            if ( flag._pIsHiddenPass( type ) )
                return true;
        }
        return false;
    }
} // namespace sw
