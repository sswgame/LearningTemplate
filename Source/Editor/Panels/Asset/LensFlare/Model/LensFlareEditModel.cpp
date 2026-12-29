#include "pch.h"

#include "Editor/Panels/Asset/LensFlare/Model/LensFlareEditModel.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Rendering/Renderer/Lighting/LensFlareSpriteBuffer.h"

namespace sw::editor
{
    namespace
    {
        struct LensFlareEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 정의(`LensFlareAsset` · `LensFlareElement`)의 PROPERTY 이름이다.
            static constexpr const utf8* kElementContainer = SW_PROPERTY_NAME_TEXT( LensFlareAsset, _listElement );
            static constexpr const utf8* kShapeAttribute   = SW_PROPERTY_NAME_TEXT( LensFlareElement, _shape );
            static constexpr const utf8* kAxisAttribute    = SW_PROPERTY_NAME_TEXT( LensFlareElement, _axisPosition );
            static constexpr const utf8* kTextureAttribute = SW_PROPERTY_NAME_TEXT( LensFlareElement, _texture );
            static constexpr const utf8* kImageShape       = "Image"; ///< 텍스처를 적는 모양
            static constexpr const utf8* kPlainShape       = "Glow";  ///< 텍스처를 뺀 원소가 갖는 모양

            static constexpr float32 kLightDepth = 0.5f; ///< 미리 보기 빛의 깊이. 깊이 범위 안이면 결과가 같다
        };
    } // namespace

    LensFlareEditModel::LensFlareEditModel( CommandStack& stack )
        : CatalogRuntimeEditModel<LensFlareAsset>{ stack, {}, CatalogFieldNaming::Member }
        , _listFlareElement{}
        , _listSoloFlare{}
    {
    }

    void LensFlareEditModel::rebuildRows()
    {
        _listFlareElement.clear();
        _listSoloFlare.clear();
        if ( isRuntimeLoaded() == false )
        {
            _runtime = LensFlareAsset{};
            return;
        }
        collectItems( getDocument().getParsed().getRootIndex(), LensFlareEditModelInternal::kElementContainer, _listFlareElement );
        if ( matchRuntimeCount( _listFlareElement.size(), _runtime._listElement.size() ) == false )
        {
            _listFlareElement.clear();
            return;
        }
        _listSoloFlare.reserve( _runtime._listElement.size() );
        for ( const LensFlareElement& element : _runtime._listElement )
        {
            shared_ptr<LensFlareAsset> pSolo = make_shared<LensFlareAsset>( _runtime );
            pSolo->_listElement.clear();
            pSolo->_listElement.push_back( element );
            _listSoloFlare.push_back( std::move( pSolo ) );
        }
    }

    string LensFlareEditModel::getShapeText( uint32 index ) const
    {
        if ( index >= _listFlareElement.size() )
            return {};
        return string( getDocument().getParsed().getElement( _listFlareElement[index] ).getAttributeValue( LensFlareEditModelInternal::kShapeAttribute ) );
    }

    bool LensFlareEditModel::addFlareElement( uint32 index )
    {
        if ( index >= _listFlareElement.size() )
            return false;
        return duplicateElement( _listFlareElement[index], { makeNumber( LensFlareEditModelInternal::kAxisAttribute, _runtime._listElement[index]._axisPosition + kNewElementAxisStep ) } );
    }

    bool LensFlareEditModel::removeFlareElement( uint32 index )
    {
        return index < _listFlareElement.size() && removeElement( _listFlareElement[index] );
    }

    bool LensFlareEditModel::setField( int32 element, string_view name, string_view text )
    {
        using Internal               = LensFlareEditModelInternal;
        const CatalogXMLText& parsed = getDocument().getParsed();
        if ( parsed.hasElement( element ) == false )
            return setText( element, name, text ); // 기반이 이유를 남긴다
        const string_view shape       = parsed.getElement( element ).getAttributeValue( Internal::kShapeAttribute );
        const bool        bHasTexture = parsed.getElement( element ).findAttributeValue( Internal::kTextureAttribute ) != nullptr;
        const bool        bSetTexture = name == Internal::kTextureAttribute && text.empty() == false;
        if ( bSetTexture && shape != Internal::kImageShape )
        {
            return setAttributes( element, {
                                               CatalogXMLNewAttribute{  string( Internal::kShapeAttribute ), string( Internal::kImageShape )},
                                               CatalogXMLNewAttribute{string( Internal::kTextureAttribute ),                  string( text )}
            } );
        }
        // 여기까지 온 텍스처 칸은 비우는 고침이거나 Image 원소의 텍스처를 바꾸는 고침이다
        const bool bClearTexture = name == Internal::kTextureAttribute && text.empty();
        const bool bLeaveImage   = name == Internal::kShapeAttribute && text != Internal::kImageShape;
        const bool bDropTexture  = bClearTexture || bLeaveImage;
        if ( bHasTexture && bDropTexture )
        {
            vector<CatalogElementAttribute> listEdit;
            listEdit.push_back( CatalogElementAttribute{ element, Internal::kShapeAttribute, bLeaveImage ? string( text ) : string( Internal::kPlainShape ) } );
            listEdit.push_back( CatalogElementAttribute{ element, Internal::kTextureAttribute, nullopt } );
            return editElements( listEdit, {} );
        }
        return setText( element, name, text );
    }

    void LensFlareEditModel::collectSprites( const float2& light, float32 aspect, vector<PreviewSprite>& outListSprite ) const
    {
        outListSprite.clear();
        if ( aspect <= 0.0f )
            return;
        vector<LensFlareRequest> listRequest( 1 );
        LensFlareRequest&        request = listRequest.front();
        request._position                = float3{ light._x / aspect, light._y, LensFlareEditModelInternal::kLightDepth }; // 단위 행렬로 투영하므로 월드 자리가 곧 NDC 다
        request._color                   = float3{ 1.0f, 1.0f, 1.0f };

        vector<LensFlareSprite>                    listComputed;
        vector<LensFlareSpriteBuffer::DrawRange>   listRange;
        vector<LensFlareSpriteBuffer::ImageSprite> listImage;
        outListSprite.reserve( _listSoloFlare.size() );
        for ( const shared_ptr<const LensFlareAsset>& pSolo : _listSoloFlare )
        {
            request._pAsset = pSolo;
            LensFlareSpriteBuffer::computeSprites( listRequest, float4x4::Identity, aspect, listComputed, listRange, listImage );
            for ( const LensFlareSprite& computed : listComputed )
            {
                const float32 fade = computed._depthFade._y;
                PreviewSprite sprite;
                sprite._center   = float2{ computed._centerHalfSize._x * aspect, computed._centerHalfSize._y };
                sprite._halfSize = float2{ computed._centerHalfSize._z * aspect, computed._centerHalfSize._w };
                sprite._color    = float3{ computed._colorShape._x * fade, computed._colorShape._y * fade, computed._colorShape._z * fade };
                sprite._shape    = pSolo->_listElement.front()._shape;
                outListSprite.push_back( sprite );
            }
        }
    }
} // namespace sw::editor
