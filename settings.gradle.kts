pluginManagement {
    repositories {
        mavenLocal()
        gradlePluginPortal()
        google()
        mavenCentral()
    }
}

plugins {
    id("org.gradle.toolchains.foojay-resolver-convention") version "1.0.0"
}

@Suppress("UnstableApiUsage")
dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        mavenLocal()
        google()
        mavenCentral()
        maven { url = uri("https://jitpack.io") }
    }
}
rootProject.name = "J2ME Loader"
include(":dexlib", ":j2me-lib")
if (!gradle.startParameter.projectProperties.containsKey("j2meEmbeddingBuild")) {
    include(":app")
}
if (gradle.startParameter.projectProperties.keys.any { it == "j2mePluginExport" || it == "j2mePluginProbe" }) {
    include(":j2me-plugin-api", ":j2me-plugin")
}
if (gradle.startParameter.projectProperties.containsKey("j2mePluginProbe")) {
    include(":j2me-plugin-probe")
}
