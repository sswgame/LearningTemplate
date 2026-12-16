#include "pch.h"

#include "Dev/Engine/Reflection/PropertyNameSource.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Log/LogOnce.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/IPropertyNameCheck.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct PropertyNameSourceInternal
        {
            /** @brief 이름 @p name 이 표 @p listName 에 없으면 오류를 적습니다. @p bFix 면 이름을 지우는 고침을 함께 적는다(`canClear` — 시퀀스 원소는 칸 하나로 지울 수 없어 없다). */
            static void validateName( const PropertyInfo& prop, const PropertyNameSource& source, const vector<hashed_string>& listName, const hashed_string& name, const bool bFix,
                                      ValidationContext& context )
            {
                if ( name.empty() || VectorUtil::contains( listName, name ) )
                    return;
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%# names '%#', which is not in the %# - %#", prop._name.c_str(), name.c_str(), source._pTableLabel, source._pFallback );
                if ( bFix == false )
                {
                    context.addError( message.view() );
                    return;
                }
                // 고침 설명에 `_pFallback` 을 붙이지 않는다. 모르는 이름에 하는 일과 빈 이름에 하는 일이 출처마다 다르다(물리 재질은 앞이 오류, 뒤가 기본 재질).
                context.addErrorWithFix( message.view(), ValidationPropertyEdit{ prop._name, string(), string( "Clear the name" ) } );
            }

            /** @brief 칸 @p prop 의 이름을 지우는 것이 고침인지입니다. 빈 이름이 오류인 출처나 `Required` 칸에서 지우면 다른 오류가 날 뿐이다. */
            static bool canClear( const PropertyInfo& prop, const PropertyNameSource& source )
            {
                return source._emptyName == PropertyNameEmpty::Allowed && prop._metadata->_bRequired == SW_FALSE;
            }

            /** @brief 올라온 출처 이름을 ", " 로 이은 글입니다(모르는 출처 오류에 보인다). */
            static string joinSourceNames()
            {
                string joined;
                for ( const PropertyNameSource* pSource : PropertyNameSource::getEntries().getItems() )
                {
                    if ( joined.empty() == false )
                        joined.append( ", " );
                    joined.append( pSource->_pName );
                }
                return joined;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( PropertyNameSource::getEntries, const PropertyNameSource, "PropertyNameSource", RegistrationOrder::Insertion, true )

    bool PropertyNameSource::collectNames( const hashed_string& source, vector<hashed_string>& outListName )
    {
        outListName.clear();
        const PropertyNameSource* pSource = NamedEntryRegistry<PropertyNameSource>::find( source.view() );
        if ( pSource == nullptr )
        {
            SW_LOG_ERROR_ONCE_FOR_ID( "Reflection.UnknownNameSource", source.view(), "PROPERTY NameSource '%#' is not a registered name source (known: %#)", source.c_str(),
                                      PropertyNameSourceInternal::joinSourceNames() );
            return false;
        }
        pSource->_pCollect( outListName );
        return true;
    }

    void PropertyNameSource::validateProperty( const PropertyInfo& prop, const void* pInstance, ValidationContext& context, PropertyNameListCache& inoutCache )
    {
        const hashed_string&      sourceName = prop._metadata->_nameSource;
        const PropertyNameSource* pSource    = NamedEntryRegistry<PropertyNameSource>::find( sourceName.view() );
        if ( pSource == nullptr )
        {
            context.addError( "Reflection.UnknownNameSource", "%# has NameSource '%#', which is not a registered name source (known: %#)", prop._name.c_str(), sourceName.c_str(),
                              PropertyNameSourceInternal::joinSourceNames() );
            return;
        }
        const bool bSingle   = prop._bIsContainer == SW_FALSE && prop._typeName.isPredefinedType( PredefinedNameType::NameType_hashed_string );
        const bool bSequence = prop._bIsContainer == SW_TRUE && prop._containerWrapper != nullptr && prop._containerWrapper->asSequence() != nullptr &&
                               prop._elementTypeName.isPredefinedType( PredefinedNameType::NameType_hashed_string );
        if ( bSingle == false && bSequence == false )
        {
            context.addError( "Reflection.NameSourceFieldType", "%# has NameSource '%#' but is not a hashed_string or vector<hashed_string> field", prop._name.c_str(), sourceName.c_str() );
            return;
        }

        // 출처 표는 검증 한 번 안에서 한 번만 모은다 — 오브젝트 하나에 같은 출처의 칸이 여럿이다(셰이프마다 재질 · 강체의 프로필).
        const auto [itCached, bFirst]         = inoutCache.try_emplace( sourceName );
        const vector<hashed_string>& listName = itCached->second;
        if ( bFirst )
            pSource->_pCollect( itCached->second );
        const void* pValue = prop.getRawPointer( pInstance );
        if ( bSingle )
        {
            PropertyNameSourceInternal::validateName( prop, *pSource, listName, *static_cast<const hashed_string*>( pValue ), PropertyNameSourceInternal::canClear( prop, *pSource ), context );
            return;
        }
        const ISequenceContainerWrapper* pSequence = prop._containerWrapper->asSequence();
        const size_t                     count     = pSequence->getSize( pValue );
        for ( size_t index = 0; index < count; ++index )
        {
            PropertyNameSourceInternal::validateName( prop, *pSource, listName, *static_cast<const hashed_string*>( pSequence->getElementConst( pValue, index ) ), false, context );
        }
    }

    namespace
    {
        /** @brief 엔진 리플렉션 검증이 이름 칸마다 부르는 창구의 구현입니다(상태가 없다). */
        class PropertyNameCheck final : public IPropertyNameCheck
        {
        public:
            void validateProperty( const PropertyInfo& prop, const void* pInstance, ValidationContext& context, PropertyNameListCache& inoutCache ) const override
            {
                PropertyNameSource::validateProperty( prop, pInstance, context, inoutCache );
            }
        };

        const PropertyNameCheck             s_propertyNameCheck{};
        const IPropertyNameCheck::Registrar s_propertyNameCheckRegistrar{ &s_propertyNameCheck };
    } // namespace
} // namespace sw
