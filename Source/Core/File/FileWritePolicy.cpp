#include "pch.h"

#include "Core/File/FileWritePolicy.h"

#include "Core/File/FileUtil.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/File/PlatformFileSystem.h"

namespace sw
{
    namespace
    {
        /** @brief 프로세스에 하나인 쓰기 정책 칸 묶음입니다. 모두 상수 초기화된다(정적 초기화 중의 쓰기도 읽는다). */
        struct FileWritePolicySlots
        {
            ObserverSlot<FileWritePolicy::WriteFilterSignature>  _writeFilter{};  ///< `registerWriteFilter`
            ObserverSlot<FileWritePolicy::RuleSignature>         _createRule{};   ///< `registerCreateRule`
            ObserverSlot<FileWritePolicy::CheckoutRuleSignature> _checkoutRule{}; ///< `registerCheckoutRule`
        };

        struct FileWritePolicyInternal
        {
            static inline FileWritePolicySlots s_policySlots{};

            /** @brief @p path 에 체크아웃하지 않은 파일이 있으면 경로와 이유를 오류로 남기고 true 입니다. */
            [[nodiscard]] static bool rejectNotOpenForEdit( const AbsolutePath& path )
            {
                const optional<AbsolutePath> lockedPath = FileWritePolicy::findNotOpenForEdit( path );
                if ( lockedPath.has_value() == false )
                    return false;
                SW_LOG_ERROR_ID( "File.NotOpenForEdit", "Refused to change %# - '%#' is read-only (not checked out), check it out first", path.str(), lockedPath->str() );
                return true;
            }

            /** @brief @p path 가 아직 없으면 이름 규칙에 맞는지 봅니다(있으면 값). 거절하면 경로와 이유를 오류로 남기고 `AccessDenied` 입니다. `validateWriteAllowed` 가 새 자리에 부른다. */
            static expected<void> validateCreateAllowed( const AbsolutePath& path )
            {
                // 이름 규칙은 새로 생기는 자리만 본다. 있는 파일을 덮어쓰거나 지우는 것은 이름을 만들지 않는다.
                FileWritePolicy::RuleSignature* const pRule = FileWritePolicyInternal::s_policySlots._createRule.get();
                if ( pRule == nullptr || FileUtil::exists( path ) )
                    return {};
                const expected<void> evaluation = pRule( path.str() );
                if ( evaluation.has_value() )
                    return {};
                SW_LOG_ERROR_ID( "File.CreateRefused", "Creating %# was refused: %#", path.str(), evaluation.error() );
                return unexpected( Error{ ErrorType::AccessDenied, "the name rule refused the new path", path.str() } );
            }
        };
    } // namespace

    FileWritePolicy::WriteFilterSubscription FileWritePolicy::registerWriteFilter( WriteFilterSignature* pFilter )
    {
        return FileWritePolicyInternal::s_policySlots._writeFilter.bind( pFilter );
    }

    FileWritePolicy::RuleSubscription FileWritePolicy::registerCreateRule( RuleSignature* pRule )
    {
        return FileWritePolicyInternal::s_policySlots._createRule.bind( pRule );
    }

    FileWritePolicy::CheckoutRuleSubscription FileWritePolicy::registerCheckoutRule( CheckoutRuleSignature* pRule )
    {
        return FileWritePolicyInternal::s_policySlots._checkoutRule.bind( pRule );
    }

    FileWritePolicy::CheckoutRuleSuspension FileWritePolicy::suspendCheckoutRule()
    {
        return CheckoutRuleSuspension{ FileWritePolicyInternal::s_policySlots._checkoutRule };
    }

    expected<void> FileWritePolicy::validateWriteAllowed( const AbsolutePath& path )
    {
        const expected<FileWriteTarget> target = FileWriteTarget::open( path );
        if ( target.has_value() == false )
            return unexpected( target.error() );
        return {};
    }

    expected<void> FileWritePolicy::validateWriteAllowed( const FileWriteTarget& target )
    {
        const AbsolutePath&         path    = target.getPath();
        WriteFilterSignature* const pFilter = FileWritePolicyInternal::s_policySlots._writeFilter.get();
        if ( pFilter != nullptr )
        {
            const expected<void> evaluation = pFilter( target );
            if ( evaluation.has_value() == false )
            {
                SW_LOG_ERROR_ID( "File.WriteRefused", "Changing %# was refused: %#", path.str(), evaluation.error() );
                return unexpected( Error{ ErrorType::AccessDenied, "the write filter refused the change", path.str() } );
            }
        }
        if ( FileWritePolicyInternal::rejectNotOpenForEdit( path ) )
            return unexpected( Error{ ErrorType::AccessDenied, "the file is read-only (not checked out)", path.str() } );
        return FileWritePolicyInternal::validateCreateAllowed( path );
    }

    optional<AbsolutePath> FileWritePolicy::findNotOpenForEdit( const AbsolutePath& path )
    {
        CheckoutRuleSignature* const   pRule = FileWritePolicyInternal::s_policySlots._checkoutRule.get();
        PlatformFileSystem::FileStatus status;
        const bool                     bNothingToCheck = pRule == nullptr || path.empty();
        if ( bNothingToCheck || PlatformFileSystem::queryStatus( path.str(), status ) == false )
            return nullopt; // 없는 자리는 지우거나 옮길 것이 없다
        if ( status._type == PlatformFileSystem::FileType::File )
            return status._bReadOnly && pRule( path.str() ) ? optional<AbsolutePath>{ path } : nullopt;
        if ( status._type != PlatformFileSystem::FileType::Folder || status._bLink )
            return nullopt; // 폴더 링크는 링크만 지운다(가리키는 폴더는 그대로다)
        optional<AbsolutePath> found;
        (void)FileUtil::forEachFolderEntry( path, ScanDepth::Recursive, [&found, pRule]( const FolderEntry& entry )
        {
            if ( entry._bReadOnly && pRule( entry._path ) ) // 나열이 준 읽기 전용 비트다 — 파일마다 상태를 다시 묻지 않는다
            {
                found = entry.makePath();
                return false;
            }
            return true;
        } ); // 폴더를 끝까지 읽지 못하면 본 데까지다. 지우기 자체가 못 지운 항목을 알린다
        return found;
    }
} // namespace sw
