/**
 * @file ModuleInstanceUtil.h
 * @brief 모듈의 API 표로 인스턴스를 만들고 내리는 절차입니다. 게임(`GameHostLoop`)과 에디터(`EditorHostModule`)가 같은 절차를 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Module/WindowHandle.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"

namespace sw
{
    class GenericWindow;

    /**
     * @struct ModuleInstanceUtil
     * @brief API 표 → 인스턴스의 공통 절차입니다. 표를 받는 곳은 동적 모듈이면 개발 도구의 적재기, 정적 링크면 호스트(`StaticGameModuleLoader`)다. 내리는 순서(타입 등록 해제 뒤 서비스 떼기)가 에디터 · 게임에서 갈라지지 않게 한 곳에 둡니다.
     */
    struct ModuleInstanceUtil
    {
        /** @brief API 표 @p TAPI 가 만드는 인스턴스 핸들 형식입니다(`create` 의 반환 — `GameHandle` · `EditorHandle`). 라이브러리 핸들(`DynamicLibraryView`)과 다른 형식이다. */
        template <typename TAPI>
        using InstanceHandleOf = decltype( std::declval<const TAPI&>().create() );

        /**
         * @brief 바인딩한 API 표로 인스턴스를 만들고 초기화합니다(에디터 · 게임 공통). 실패하면 만든 것을 부수고 핸들을 비웁니다.
         * @p initialize 는 핸들 하나를 받아 그 모듈 종류의 초기화를 부릅니다(인자가 종류마다 다르다). @note @p bRequireDevice 면 디바이스가 없을 때 만들지 않습니다. `RHI::getDevice()` 는 널 참조를 반환하므로 묻는 것 자체가 죽는
         *       길이고, 만들어 봐야 초기화가 실패할 것이 정해져 있습니다. 전용 서버의 게임은 디바이스 없이(nullptr) 만듭니다.
         * @p linkSubsystemSlots 는 모듈에 호스트 서비스 범위를 묶는다(표의 `registerService`). `destroyInstance` 가 늘 묶기를 풀므로 만들 때마다 다시 묶어야 한다 —
         * 인자로 받아 묶지 않고 만드는 길(게임 재시작이 그랬다: 새 게임이 범위 없이 엔진 폴백 창구로 돌았다)을 없앤다.
         */
        template <typename TAPI, typename TLinkSubsystemSlots, typename TInitialize>
        [[nodiscard]] static bool createInstance( const TAPI& api, InstanceHandleOf<TAPI>& pOutHandle, const TLinkSubsystemSlots& linkSubsystemSlots, const TInitialize& initialize, RHI* pRHI,
                                                  bool bRequireDevice, const utf8* pModuleLabel )
        {
            pOutHandle            = nullptr;
            const bool bHasDevice = pRHI != nullptr && pRHI->hasDevice();
            if ( bRequireDevice && bHasDevice == false )
            {
                SW_LOG_ERROR_ID( "ModuleInstanceUtil.NoRHIDeviceInstance", "No RHI device - %# instance is not created", pModuleLabel );
                return false;
            }

            linkSubsystemSlots();
            pOutHandle = api.create();
            if ( pOutHandle == nullptr )
            {
                SW_LOG_ERROR_ID( "ModuleInstanceUtil.FailedCreateInstance", "Failed to create %# instance", pModuleLabel );
                return false;
            }

            if ( initialize( pOutHandle ) == false ) // 초기화 인자는 모듈 종류마다 다르다(게임은 창만, 에디터는 창과 디바이스) — 부르는 쪽이 정한다
            {
                SW_LOG_ERROR_ID( "ModuleInstanceUtil.FailedInitializeInstance", "Failed to initialize %# instance", pModuleLabel );
                if ( api.destroy != nullptr )
                    api.destroy( pOutHandle );
                pOutHandle = nullptr;
                return false;
            }
            SW_LOG_INFO_ID( "ModuleInstanceUtil.ModuleInstanceInitialized", "Module instance initialized: %#", pModuleLabel );
            return true;
        }

        /**
         * @brief 인스턴스를 내립니다(에디터 · 게임 공통): shutdown → destroy → (표를 놓으면) 모듈 타입 등록 해제 → 서비스 떼기 → 핸들 비우기
         *        → (표를 놓으면) API 표 비우기.
         * @details 타입 등록 해제가 그 모듈의 살아 있는 컴포넌트를 지웁니다. 그 소멸자는 모듈 코드라 서비스가 아직 붙어 있는 동안이어야 합니다.
         *          @p unregisterTypes 는 등록을 쥔 쪽의 걷기다(게임은 `IGameModuleLoader::unregisterModuleTypes`, 에디터는 리로드 매니저 — 동적 구성은 라이브러리의 `ModuleLibrary::unregisterTypes`).
         *          표를 받지 않았으면(바인딩 실패 · 결함 뒤 · 두 번째 종료) 걷을 등록도 이 길로 오르지 않았으니 부르지 않는다.
         */
        template <typename TAPI, typename TUnregisterTypes>
        static void destroyInstance( TAPI& inoutAPI, InstanceHandleOf<TAPI>& pInOutHandle, bool bReleaseAPITable, const TUnregisterTypes& unregisterTypes )
        {
            const bool bTableBound = inoutAPI.destroy != nullptr;
            if ( pInOutHandle != nullptr && inoutAPI.shutdown != nullptr )
                inoutAPI.shutdown( pInOutHandle );
            if ( pInOutHandle != nullptr && inoutAPI.destroy != nullptr )
                inoutAPI.destroy( pInOutHandle );
            if ( bReleaseAPITable && bTableBound )
                unregisterTypes();
            if ( inoutAPI.registerService != nullptr )
                inoutAPI.registerService( nullptr );
            pInOutHandle = nullptr;
            if ( bReleaseAPITable )
                inoutAPI = {};
        }
    };
} // namespace sw
