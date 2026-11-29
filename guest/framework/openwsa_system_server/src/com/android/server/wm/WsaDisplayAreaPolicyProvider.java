package com.android.server.wm;

import android.util.Slog;
import java.util.ArrayList;
import java.util.List;

/**
 * OpenWSA clean-room open-source DisplayAreaPolicy.Provider.
 * Configures a single desktop TaskDisplayArea plus an ImePlaceholder feature on trusted displays.
 */
public class WsaDisplayAreaPolicyProvider implements DisplayAreaPolicy.Provider {
    private static final String TAG = "OpenWsaDisplayArea";
    private static final int FEATURE_IME_PLACEHOLDER = 7;
    private static final int TYPE_INPUT_METHOD = 2011;        // 0x7db
    private static final int TYPE_INPUT_METHOD_DIALOG = 2012; // 0x7dc

    @Override
    public DisplayAreaPolicy instantiate(
            WindowManagerService wmService,
            DisplayContent content,
            RootDisplayArea root,
            DisplayArea.Tokens imeContainer) {
        Slog.i(TAG, "Instantiating OpenWSA DisplayAreaPolicy");
        TaskDisplayArea defaultTda = new TaskDisplayArea(
                content, wmService, "DefaultTaskDisplayArea", 1 /* FEATURE_DEFAULT_TASK_CONTAINER */);
        List<TaskDisplayArea> tdaList = new ArrayList<>();
        tdaList.add(defaultTda);

        DisplayAreaPolicyBuilder.HierarchyBuilder rootHierarchy =
                new DisplayAreaPolicyBuilder.HierarchyBuilder(root);
        rootHierarchy.setImeContainer(imeContainer).setTaskDisplayAreas(tdaList);

        if (content.isTrusted()) {
            DisplayAreaPolicyBuilder.Feature imePlaceholder =
                    new DisplayAreaPolicyBuilder.Feature.Builder(
                            wmService.mPolicy, "ImePlaceholder", FEATURE_IME_PLACEHOLDER)
                            .and(TYPE_INPUT_METHOD, TYPE_INPUT_METHOD_DIALOG)
                            .build();
            rootHierarchy.addFeature(imePlaceholder);
        }

        return new DisplayAreaPolicyBuilder()
                .setRootHierarchy(rootHierarchy)
                .build(wmService);
    }
}
