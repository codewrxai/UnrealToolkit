/**
 * UnrealToolkit intro shell for the UE 5.9 Wasm page (optional).
 *
 * Registered with the page's intro-shell slot (ue.shell.register, hideLoader: true): it hides the page's own progress bar
 * and start-up steps, draws nothing, and posts the page's download and start-up progress to the embedding page as
 * OnLoadProgress { progress: 0..100 }, so the host's splash is the only splash the player sees. When the game's bridge
 * shim starts (UnrealToolkit plugin), it takes over progress reporting from the engine's own events and calls
 * window.unrealToolkitShell.handOver(), which stops this script. When the page lifts its cover (the shell's handoff, after
 * the game is ready, its pipeline hold and its first canvas frame), the shell dispatches the window event
 * "unreal-toolkit:cover-lifting": the shim posts OnLoadComplete then, so the host's splash lifts onto the drawn game and
 * never onto the page's own cover.
 *
 * Install: copy this file to <Project>/Build/Wasm/Template/shell/ and set, in Platforms/Wasm/Config/WasmEngine.ini,
 *   [/Script/WasmTargetPlatform.WasmTargetSettings]
 *   IntroShellScript=shell/unreal-toolkit-shell.js
 *
 * Syntax floor: ES2020, like every script of the page template (Engine/Platforms/Wasm/Docs/PageContract.md).
 */
(() => {
    /** Tag every bridge envelope carries (the Babylon Toolkit EventBus envelope). */
    const SOURCE_TAG = "eventbus";

    /** Progress is reported in percent. */
    const MAXIMUM_PROGRESS = 100;

    /** The window event dispatched when the page starts lifting its cover; the bridge shim waits for it. */
    const COVER_LIFTING_EVENT = "unreal-toolkit:cover-lifting";

    /** The page's progress bar; it publishes the overall percentage on aria-valuenow even while hidden. */
    const PROGRESS_BAR_ID = "progressbar";

    /** The last percentage posted, so unchanged values are not posted again. */
    let lastPostedProgress = 0;

    /** True once the game's bridge shim took over progress reporting. */
    let isHandedOver = false;

    /** Watches the page's progress bar; set once the shell is shown. */
    let progressObserver = null;

    /** True once the shell registered with the page's intro-shell slot (the page then calls handoff before its cover lifts). */
    let isRegistered = false;

    /** True once the page called handoff: its cover is lifting. */
    let isCoverLifting = false;

    /**
     * Finds the origin of the page that embeds the game, so progress is posted to that page only.
     * @returns {string | null} The parent's origin, or null when the game is not embedded or the origin is unknown.
     */
    const resolveHostOrigin = () => {
        if (window.parent === window) {
            return null;
        }
        const ancestorOrigins = window.location.ancestorOrigins;
        if (ancestorOrigins && ancestorOrigins.length > 0) {
            return ancestorOrigins[0];
        }
        if (!document.referrer) {
            return null;
        }
        try {
            return new URL(document.referrer).origin;
        } catch {
            return null;
        }
    };

    /** The embedding page's origin, or null (nothing is posted then). */
    const hostOrigin = resolveHostOrigin();

    /**
     * Reads the page's overall load percentage.
     * @returns {number} 0 to 100.
     */
    const readPageProgress = () => {
        const progressBar = document.getElementById(PROGRESS_BAR_ID);
        if (!progressBar) {
            return 0;
        }
        const percent = Number(progressBar.getAttribute("aria-valuenow"));
        return Number.isFinite(percent) ? Math.min(MAXIMUM_PROGRESS, Math.max(0, percent)) : 0;
    };

    /**
     * Posts OnLoadProgress to the embedding page when the percentage grew.
     * @param {number} percent 0 to 100.
     */
    const postProgress = (percent) => {
        const rounded = Math.round(percent);
        if (isHandedOver || hostOrigin === null || rounded <= lastPostedProgress) {
            return;
        }
        lastPostedProgress = rounded;
        window.parent.postMessage({ source: SOURCE_TAG, message: "OnLoadProgress", data: { progress: rounded } }, hostOrigin);
    };

    /** Starts following the page's progress bar. */
    const followPageProgress = () => {
        const progressBar = document.getElementById(PROGRESS_BAR_ID);
        if (!progressBar) {
            return;
        }
        progressObserver = new MutationObserver(() => postProgress(readPageProgress()));
        progressObserver.observe(progressBar, { attributes: true, attributeFilter: ["aria-valuenow"] });
        postProgress(readPageProgress());
    };

    /** The hand-over point the bridge shim calls; returns the last percentage posted, so progress never goes back. */
    window.unrealToolkitShell = {
        /** True when the page will call the shell's handoff before it lifts its cover. */
        get isRegistered() {
            return isRegistered;
        },
        /** True once the page's cover is lifting (the shim posts OnLoadComplete at once then). */
        get isCoverLifting() {
            return isCoverLifting;
        },
        /** The window event dispatched when the cover starts lifting. */
        coverLiftingEvent: COVER_LIFTING_EVENT,
        /**
         * Stops this script's reporting.
         * @returns {number} The last percentage posted, 0 to 100.
         */
        handOver() {
            isHandedOver = true;
            if (progressObserver) {
                progressObserver.disconnect();
                progressObserver = null;
            }
            return lastPostedProgress;
        },
    };

    if (!window.ue || !window.ue.shell) {
        console.warn("UnrealToolkit shell: this page has no intro-shell slot (ue.shell); nothing registered");
        return;
    }
    isRegistered = window.ue.shell.register({
        hideLoader: true,
        /** Draws nothing: the embedding page shows the splash. Starts the progress reporting. */
        show() {
            followPageProgress();
        },
        /** The page lifts its cover next: tells the bridge shim, which posts OnLoadComplete to the host. */
        handoff() {
            isCoverLifting = true;
            window.dispatchEvent(new CustomEvent(COVER_LIFTING_EVENT));
        },
    }) === true;
})();
