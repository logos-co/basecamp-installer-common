import QtQuick
import QtTest
import "../../qml/Installer/Types.js" as T
import "../../qml/Installer/Availability.js" as Availability

TestCase {
    name: "Availability"

    function test_each_reason_has_its_own_words() {
        const R = T.NotAvailableReason
        const seen = {}
        for (const r of [R.NoVariantsPublished, R.BuildFlavorMismatch, R.PlatformMismatch,
                         R.NotOnLogosStorage, R.NotOverHttp]) {
            const text = Availability.notAvailableText(r)
            verify(text.length > 0)
            verify(!seen[text], text)
            seen[text] = true
        }
        compare(Availability.notAvailableText(R.Available), "Not available")
    }

    function test_nothing_for_this_platform_names_it() {
        compare(Availability.nothingForThisPlatform("linux-x86_64").subtitle,
                "No configured repository publishes a build for linux-x86_64.")
        compare(Availability.nothingForThisPlatform("").subtitle,
                "No configured repository publishes a build for this platform.")
    }

    function test_dev_build_is_told_by_its_suffix() {
        verify(Availability.isDevBuild("linux-x86_64-dev"))
        verify(Availability.isDevBuild("darwin-arm64-dev"))
        verify(!Availability.isDevBuild("linux-x86_64"))
        verify(!Availability.isDevBuild(""))
        verify(!Availability.isDevBuild(undefined))
    }

    // logos-basecamp#328: a dev build blamed the package or the repositories.
    function test_dev_build_names_itself_not_the_package() {
        const R = T.NotAvailableReason
        compare(Availability.notAvailableText(R.BuildFlavorMismatch, "linux-x86_64-dev"),
                "Needs a portable build of Basecamp.")
        compare(Availability.notAvailableText(R.BuildFlavorMismatch, "linux-x86_64"),
                "Not available for this build flavor (dev / portable / release).")
        compare(Availability.notAvailableText(R.PlatformMismatch, "linux-x86_64-dev"),
                "Not available for this platform.")

        const empty = Availability.nothingForThisPlatform("linux-x86_64-dev")
        compare(empty.title, "Nothing installable on a dev build")
        verify(empty.subtitle.indexOf("repository") < 0, empty.subtitle)
        verify(empty.subtitle.indexOf("x86_64") < 0, empty.subtitle)
    }

    function test_dev_build_notice_only_on_a_dev_build() {
        compare(Availability.devBuildNotice("linux-x86_64"), null)
        compare(Availability.devBuildNotice(""), null)
        const notice = Availability.devBuildNotice("linux-x86_64-dev")
        compare(notice.severity, "info")
        verify(notice.title.length > 0)
        verify(notice.message.indexOf(Availability.portableBuildsUrl) >= 0, notice.message)
    }

    // What keeps a package from being planned, in words (basecamp#595).
    function need(name, version, range, anyRelease, chosen) {
        return { name: name, displayName: name, version: version, range: range,
                 anyRelease: anyRelease, chosen: chosen }
    }

    function test_a_range_no_release_meets_names_who_asks_it() {
        compare(Availability.conflictText({
            displayName: "Delivery Module", conflictCause: "missing", newestVersion: "0.3.3",
            newestIn: "Logos",
            needs: [need("Chat", "0.4.0", ">=0.4.0", false, false),
                    need("Chat Module", "0.4.0", ">=0.4.0", false, false)]
        }), "Chat 0.4.0 and Chat Module 0.4.0 need Delivery Module 0.4.0 or newer. "
            + "The newest in Logos is 0.3.3.")
        // Only the repository searched is spoken for.
        compare(Availability.conflictText({
            displayName: "Delivery Module", conflictCause: "missing", newestIn: "Logos",
            needs: [need("Chat", "0.4.0", ">=0.4.0", false, false)]
        }), "Chat 0.4.0 needs Delivery Module 0.4.0 or newer. Logos has no release of it.")
    }

    function test_ranges_no_release_meets_together() {
        compare(Availability.conflictText({
            displayName: "Delivery Module", conflictCause: "incompatible",
            needs: [need("Chat", "0.4.0", "<1.0.0", true, false), need("Wallet", "2.0.0", ">=1.0.0", true, true)]
        }), "Chat 0.4.0 needs Delivery Module older than 1.0.0, but Wallet 2.0.0 needs 1.0.0 or newer. "
            + "No release fits both.")
        compare(Availability.conflictText({
            displayName: "Delivery Module", conflictCause: "incompatible",
            needs: [need("Chat", "0.4.0", "<1.0.0", true, false), need("Notes", "1.0", "<1.0.0", true, false),
                    need("Wallet", "2.0.0", ">=1.0.0", true, true)]
        }), "Chat 0.4.0 and Notes 1.0 need Delivery Module older than 1.0.0, but Wallet 2.0.0 needs "
            + "1.0.0 or newer. No release fits both.")
    }

    function test_a_pick_outside_a_range_says_whose() {
        compare(Availability.conflictText({
            displayName: "Delivery Module", conflictCause: "picked", version: "0.3.0",
            needs: [need("Chat", "0.4.0", ">=0.4.0", true, false), need("Wallet", "2.0.0", "", true, true)]
        }), "You picked Delivery Module 0.3.0, but Chat 0.4.0 needs 0.4.0 or newer.")
    }

    function test_a_package_no_repository_has() {
        compare(Availability.conflictText({
            name: "ghost", conflictCause: "absent", needs: [need("App", "1.0", ">=1.0.0", false, false)]
        }), "App 1.0 needs ghost, which none of your repositories has.")
        compare(Availability.conflictText({ name: "fine" }), "")
    }

    // The details' notice: every blocker's why, a line each (basecamp#595).
    function test_what_blocks_a_plan_a_line_each() {
        compare(Availability.blockedText([]), "")
        compare(Availability.blockedText(undefined), "")
        compare(Availability.blockedText([
            { displayName: "Delivery Module", conflictCause: "missing", newestVersion: "0.3.3",
              newestIn: "Logos", needs: [need("Chat", "0.4.0", ">=0.4.0", false, false)] },
            { name: "ghost", conflictCause: "absent", needs: [need("Chat", "0.4.0", "", false, false)] }
        ]), "Chat 0.4.0 needs Delivery Module 0.4.0 or newer. The newest in Logos is 0.3.3.\n"
            + "Chat 0.4.0 needs ghost, which none of your repositories has.")
        // One with nothing more to say is still named; none: the general line.
        compare(Availability.blockedText([
            { displayName: "Delivery Module", conflictCause: "missing", newestIn: "Logos",
              needs: [need("Chat", "0.4.0", ">=0.4.0", false, false)] },
            { displayName: "Wallet Module", conflict: true }
        ]), "Chat 0.4.0 needs Delivery Module 0.4.0 or newer. Logos has no release of it.\n"
            + "Wallet Module couldn't be resolved.")
        compare(Availability.blockedText([{ name: "a", conflict: true }, { name: "b", found: false }]),
                "Some required packages could not be resolved. Adjust versions or check your repositories.")
    }

    function test_ranges_in_words() {
        compare(Availability.rangeWords(">=0.4.0"), "0.4.0 or newer")
        compare(Availability.rangeWords(">0.4.0"), "newer than 0.4.0")
        compare(Availability.rangeWords("<=1.0.0"), "1.0.0 or older")
        compare(Availability.rangeWords("<1.0.0"), "older than 1.0.0")
        compare(Availability.rangeWords("=1.2.0"), "1.2.0")
        compare(Availability.rangeWords("1.2.0"), "1.2.0")
        compare(Availability.rangeWords("^1.2.0"), "a version matching “^1.2.0”")
        compare(Availability.rangeWords(">=1.0.0 <2.0.0"), "a version matching “>=1.0.0 <2.0.0”")
        compare(Availability.rangeWords(""), "any version")
    }
}
