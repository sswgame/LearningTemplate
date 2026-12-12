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
            [[nodiscard]] static bool refuseNotOpenForEdit( const AbsolutePath& path )
            {
                const optional<AbsolutePath> lockedPath = FileWritePolicy::findNotOpenForEdit( path );
                if ( lockedPath.has_value() == false )
                    return false;
                SW_LOG_ERROR_ID( "File.NotOpenForEdit", "Refused to change %# - '%#' is read-only (not checked out), check it out first", path.str(), lockedPath->str() );
                return true;
            }
        };
    } // namespace

    FileWritePolicy::WriteFilterSubscription FileWritePolicy::registerWriteFilter( WriteFilterSignature* filter )
    {
        return FileWritePolicyInternal::s_policySlots._writeFilter.bind( filter );
    }

    FileWritePolicy::RuleSubscription FileWritePolicy::registerCreateRule( RuleSignature* rule )
    {
        return FileWritePolicyInternal::s_policySlots._createRule.bind( rule );
    }

    FileWritePolicy::CheckoutRuleSubscription FileWritePolicy::registerCheckoutRule( CheckoutRuleSignature* rule )
    {
        return FileWritePolicyInternal::s_policySlots._checkoutRule.bind( rule );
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
        const AbsolutePath&         path   = target.getPath();
        WriteFilterSignature* const filter = FileWritePolicyInternal::s_policySlots._writeFilter.get();
        if ( filter != nullptr )
        {
            const expected<void> evaluation = filter( target );
            if ( evaluation.has_value() == false )
            {
                SW_LOG_ERROR_ID( "File.WriteRefused", "Changing %# was refused: %# (%#)", path.str(), evaluation.error().message(), evaluation.error().detail() );
                return unexpected( Error{ ErrorKind::AccessDenied, "the write filter refused the change", path.str() } );
            }
        }
        if ( FileWritePolicyInternal::refuseNotOpenForEdit( path ) )
            return unexpected( Error{ ErrorKind::AccessDenied, "the file is read-only (not checked out)", path.str() } );
        return validateCreateAllowed( path );
    }

    expected<void> FileWritePolicy::validateCreateAllowed( const AbsolutePath& path )
    {
        // 이름 규칙은 새로 생기는 자리만 본다. 있는 파일을 덮어쓰거나 지우는 것은 이름을 만들지 않는다.
        RuleSignature* const rule = FileWritePolicyInternal::s_policySlots._createRule.get();
        if ( rule == nullptr || FileUtil::exists( path ) )
            return {};
        const expected<void> evaluation = rule( path.str() );
        if ( evaluation.has_value() )
            return {};
        SW_LOG_ERROR_ID( "File.CreateRefused", "Creating %# was refused: %# (%#)", path.str(), evaluation.error().message(), evaluation.error().detail() );
        return unexpected( Error{ ErrorKind::AccessDenied, "the name rule refused the new path", path.str() } );
    }

    optional<AbsolutePath> FileWritePolicy::findNotOpenForEdit( const AbsolutePath& path )
    {
        CheckoutRuleSignature* const   rule = FileWritePolicyInternal::s_policySlots._checkoutRule.get();
        PlatformFileSystem::FileStatus status;
        const bool                     bNothingToCheck = rule == nullptr || path.empty();
        if ( bNothingToCheck || PlatformFileSystem::queryStatus( path.str(), status ) == false )
            return nullopt; // 없는 자리는 지우거나 옮길 것이 없다
        if ( status._kind == PlatformFileSystem::FileKind::File )
            return status._bReadOnly && rule( path.str() ) ? optional<AbsolutePath>{ path } : nullopt;
        if ( status._kind != PlatformFileSystem::FileKind::Folder || status._bLink )
            return nullopt; // 폴더 링크는 링크만 지운다(가리키는 폴더는 그대로다)
        optional<AbsolutePath> found;
        (void)FileUtil::forEachFolderEntry( path, ScanDepth::Recursive, [&found, rule]( const FolderEntry& entry )
        {
            const bool bReadOnlyFile = entry._bFolder == false && FileUtil::isReadOnlyFile( entry.makePath() );
            if ( bReadOnlyFile && rule( entry._path ) )
            {
                found = entry.makePath();
                return false;
            }
            return true;
        } ); // 폴더를 끝까지 읽지 못하면 본 데까지다. 지우기 자체가 못 지운 항목을 알린다
        return found;
    }
} // namespace sw
