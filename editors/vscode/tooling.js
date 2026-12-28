'use strict';
const {registerLazyGroup}=require('./command-groups');

// Command-only tools are not loaded or initialized during language activation.
const groups = [
  { ids: ['ultima.runBenchmark', 'ultima.profileCompiler'],
    create: (v,c) => require('./benchmarks').create_benchmarks_commands(v,c) },
  { ids: ['ultima.inspectAssembly', 'ultima.inspectIR', 'ultima.inspectObjectMetrics', 'ultima.compareGeneratedCode'],
    create: (v,c) => require('./code-inspection').create_inspection_commands(v,c) },
  { ids: ['ultima.prepareProfilingExecutable', 'ultima.profileNativeExecutable'],
    create: (v,c) => require('./native-profile').create_native_profile_commands(v,c) },
  { ids: ['ultima.openFlameGraph', 'ultima.compareProfiles'],
    create: (v,c) => require('./flamegraph').create_flamegraph_commands(v,c) },
  { ids: ['ultima.profileMemory', 'ultima.openMemoryProfile', 'ultima.compareMemoryProfiles'],
    create: (v,c) => require('./memory-profile').create_memory_profile_commands(v,c) },
  { ids: ['ultima.runMemcheck', 'ultima.openMemoryErrors'],
    create: (v,c) => require('./memory-errors').create_memory_errors_commands(v,c) },
  { ids: ['ultima.inspectBinary', 'ultima.checkObjectInterop'],
    create: (v,c) => require('./binary-inspection').create_binary_inspection_commands(v,c) },
  { ids: ['ultima.inspectArchive', 'ultima.analyzeObjects'],
    create: (v,c) => require('./archive-inspection').create_archive_inspection_commands(v,c) },
  { ids: ['ultima.inspectLinkerMap', 'ultima.compareLinkerMaps'],
    create: (v,c) => require('./linker-map').create_linker_maps_commands(v,c) },
  { ids: ['ultima.openSizeTreemap', 'ultima.checkSizeBudgets'],
    create: (v,c) => require('./size-explorer').create_size_explorer_commands(v,c) },
  { ids: ['ultima.measureBuildPerformance', 'ultima.measureCompilationScalability', 'ultima.profileTranslationUnits', 'ultima.showBuildPerformanceHistory', 'ultima.exportUnitProfile', 'ultima.compareUnitProfiles', 'ultima.checkProfileBudgets', 'ultima.openProfileDashboard'],
    create: (v,c) => require('./build-performance').create_build_performance_commands(v,c) },
  { ids: ['ultima.inspectDependencies', 'ultima.exportDependencyGraph', 'ultima.reviewHeaderCoupling'],
    create: (v,c) => require('./dependency-graph').create_dependency_graph_commands(v,c) },
];
function registerTooling(vscode,context) {
  for (const group of groups) registerLazyGroup(vscode,context,group.ids,group.create);
}
module.exports={groups,registerTooling};
