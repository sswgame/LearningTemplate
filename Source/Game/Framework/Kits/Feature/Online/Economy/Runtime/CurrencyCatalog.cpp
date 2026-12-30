#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    /** @brief `<Funding>` 한 줄의 스키마입니다. 가상 화폐가 차감할 재원 자산입니다. */
    REFLECT()
    struct CurrencyFundingDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _asset{};
    };

    /** @brief `<Currency>` 의 칸입니다. 화폐 정의에 재원 줄을 더합니다(줄은 원장 자산 id 로 검사해 `_listFundingAsset` 에 옮깁니다). */
    REFLECT()
    struct CurrencyParams : public CurrencyDef
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Funding" )
        vector<CurrencyFundingDef> _listFunding{};
    };

    namespace
    {
        /** @brief 재원이 모두 정의된 비가상 화폐이면 true 입니다. */
        bool hasValidFunding( const CurrencyCatalog& catalog, const CurrencyDef& def )
        {
            for ( const LedgerAssetID& funding : def._listFundingAsset )
            {
                const CurrencyDef* pFunding = catalog.findCurrency( funding.getText() );
                if ( pFunding == nullptr || pFunding->isVirtual() )
                    return false;
            }
            return true;
        }
    } // namespace

    CurrencyCatalog::CurrencyCatalog()
        : _listCurrency{}
        , _ledgerPolicy{ *this }
    {
    }

    void CurrencyCatalog::addCurrency( const CurrencyDef& def )
    {
        VectorUtil::upsertBy<&CurrencyDef::_id>( _listCurrency, def );
    }

    const CurrencyDef* CurrencyCatalog::findCurrency( string_view id ) const
    {
        return VectorUtil::findBy<&CurrencyDef::_id>( _listCurrency, id );
    }

    int64 CurrencyCatalog::getBalanceCap( string_view assetID ) const
    {
        const CurrencyDef* pDef = findCurrency( assetID );
        return pDef != nullptr ? pDef->_cap : 0;
    }

    bool CurrencyCatalog::isTransferable( string_view assetID ) const
    {
        const CurrencyDef* pDef = findCurrency( assetID );
        return pDef == nullptr || pDef->_bPaid == false;
    }

    XMLElementReadResult CurrencyCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 오류다(readProperties 가 남긴다).
        // 행 하나라도 틀리면 파일째 받지 않는다. 틀린 행만 빼고 뜨면 빠진 유료 화폐가 정의 없는 자산이 되어 이전 가능 · 상한 없음(`isTransferable` · `getBalanceCap`)으로 읽힌다.
        using Element                          = XMLCatalogElement<CurrencyCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CurrencyCatalog::loadCurrency>( "Currency" ),
        };
        const XMLElementReadResult result        = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        bool                       bFundingValid = true;
        // 가상 화폐의 재원은 정의된 비가상 화폐여야 한다. 적힌 순서와 상관없이 모두 읽은 뒤에 확인한다.
        for ( const CurrencyDef& def : _listCurrency )
        {
            if ( hasValidFunding( *this, def ) == false )
            {
                context.addError( "CurrencyCatalog.VirtualCurrencyFundsUnknown", "virtual currency '%#' funds from an unknown or virtual currency", def._id );
                bFundingValid = false;
            }
        }
        return bFundingValid ? result : XMLElementReadResult::makeFailed();
    }

    bool CurrencyCatalog::loadCurrency( const XMLNode& node, ValidationContext& context )
    {
        auto [params, bValid] = XMLFields::readProperties<CurrencyParams>( node, context );
        if ( bValid == false )
            return false;
        if ( LedgerAssetID::isValid( params._id ) == false )
        {
            context.addError( "CurrencyCatalog.CurrencyIdMustZ", "currency id '%#' must be [0-9a-z_.-]", params._id );
            bValid = false;
        }
        for ( const CurrencyFundingDef& funding : params._listFunding )
        {
            const optional<LedgerAssetID> fundingAsset = LedgerAssetID::tryParse( funding._asset );
            if ( fundingAsset.has_value() == false )
            {
                context.addError( "CurrencyCatalog.FundingAssetInvalid", "currency '%#' funds from '%#', which is not a ledger asset id ([0-9a-z_.-])", params._id, funding._asset );
                bValid = false;
                continue;
            }
            params._listFundingAsset.push_back( *fundingAsset );
        }
        if ( bValid )
            addCurrency( params );
        return bValid;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<CurrencyCatalog>::load`). 상한 정책이 이 객체를 참조로 들어 옮길 수 없으므로 다시 읽으면 떼어 낸다. */
    SW_MODULE_SHARED_ASSET_CACHE( CurrencyCatalog, CurrencyCatalog, SW_KIT_API, CurrencyCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<CurrencyCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "CurrencyCatalog.cpp.gen.inl"
