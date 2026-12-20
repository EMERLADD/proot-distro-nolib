pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google()
        mavenCentral()
    }
}

rootProject.name = "pr"
include(":proot-engine")
include(":chdn-engine")
val requestedTasks = gradle.startParameter.taskNames.filterNot { it.startsWith("-") }
val sdkTasksOnly = requestedTasks.isNotEmpty() && requestedTasks.all {
    it.removePrefix(":").substringBefore(":") in setOf("chdn-engine", "proot-engine")
}
if (!sdkTasksOnly && !providers.gradleProperty("pdnEngineOnly").orNull.toBoolean()) {
    include(":app")
    include(":termlib")
}
