#include "pch.h"

#include "Dev/Tools/Cook/Interface/CookDataValidator.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Cook/CookSourceRules.h"

namespace sw
{
    SW_DEFINE_REGISTRY( CookDataValidator::getEntries, RegistrationList<const CookDataValidator>, RegistrationOrder::ByOrderThenName )

    bool CookDataValidator::validateSources( const AbsolutePath& contentRoot, const unordered_set<string>* const pReachedAsset )
    {
        bool bValid = true;
        for ( const CookDataValidator* pValidator : getEntries().getItems() )
        {
            vector<CookSourceFile> listSource;
            if ( CookSourceRules::collectFilesToCook( contentRoot, { pValidator->_extension }, listSource ) == false )
                return false; // 까닭은 훑기가 남겼다
            for ( const CookSourceFile& source : listSource )
            {
                if ( pReachedAsset != nullptr && ContainerUtil::contains( *pReachedAsset, source.getAssetID() ) == false )
                    continue;
                if ( pValidator->_pValidate( source.getAssetID() ) )
                    continue;
                SW_LOG_ERROR_ID( "CookDataValidator.SourceRejected", "쿠킹: 검사 '%#' 가 '%#' 를 거절했습니다(이유는 위에 있습니다)", pValidator->_pName, source.getAssetID() );
                bValid = false;
            }
        }
        return bValid;
    }
} // namespace sw
