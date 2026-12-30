#include "pch.h"

#include "Engine/Network/HTTP/IFileServeMount.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

#include "Foundation/AsyncFile/IContentFileSource.h"

namespace sw
{
    namespace
    {
        struct IFileServeMountInternal
        {
            /** @brief 기동 창구의 자리입니다(이미지에 하나, DevTools 의 정적 등록자가 건다). */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getMountTarget, build::PresentInDev<const IFileServeMount>, "FileServeMount" )
        };
    } // namespace

    const IFileServeMount* IFileServeMount::find()
    {
        return RegistrationUtil::getDevRequired( IFileServeMountInternal::getMountTarget() );
    }

    Subscription IFileServeMount::subscribe( const IFileServeMount* pMount )
    {
        return RegistrationUtil::bindOrLogError( IFileServeMountInternal::getMountTarget(), pMount, "Fileserve mount" );
    }
} // namespace sw
