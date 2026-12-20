import org.gradle.testing.jacoco.tasks.JacocoReport
import org.gradle.testing.jacoco.tasks.JacocoCoverageVerification

plugins {
    id("com.android.library")
    id("org.jetbrains.kotlin.android")
    `maven-publish`
    signing
    jacoco
}

jacoco { toolVersion = "0.8.12" }

val chdnClasses = fileTree(layout.buildDirectory.dir("tmp/kotlin-classes/debug")) {
    include("id/or/oo/chdn/engine/Chdn*.class")
}
val chdnJavaClasses = fileTree(layout.buildDirectory.dir("intermediates/javac/debug/compileDebugJavaWithJavac/classes")) {
    include("id/or/oo/chdn/engine/Chdn*.class")
}
val chdnExecution = layout.buildDirectory.file("jacoco/testDebugUnitTest.exec")

val chdnCoverageReport = tasks.register<JacocoReport>("chdnCoverageReport") {
    dependsOn("testDebugUnitTest")
    classDirectories.setFrom(chdnClasses, chdnJavaClasses)
    sourceDirectories.setFrom(files("src/main/java"))
    executionData.setFrom(chdnExecution)
    reports { xml.required.set(true); html.required.set(true) }
}

tasks.register<JacocoCoverageVerification>("chdnCoverage") {
    dependsOn(chdnCoverageReport)
    classDirectories.setFrom(chdnClasses, chdnJavaClasses)
    executionData.setFrom(chdnExecution)
    violationRules {
        rule {
            limit { counter = "LINE"; minimum = "0.80".toBigDecimal() }
        }
    }
}

val chdnBinary = rootProject.file("../build/proot-distro-nolib/arm64/chdn")
val generatedJniLibsDir = layout.buildDirectory.dir("generated/chdnJniLibs")
val stageChdnPrograms = tasks.register<Sync>("stageChdnPrograms") {
    inputs.file(chdnBinary)
    from(chdnBinary) {
        into("arm64-v8a")
        rename { "libchdn.so" }
    }
    into(generatedJniLibsDir)
}
tasks.matching { it.name == "preBuild" }.configureEach { dependsOn(stageChdnPrograms) }

android {
    namespace = "id.or.oo.chdn.engine"
    compileSdk = 36
    ndkVersion = "26.3.11579264"

    publishing {
        singleVariant("release") {
            withSourcesJar()
        }
    }

    defaultConfig {
        minSdk = 28
        consumerProguardFiles("consumer-rules.pro")
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        ndk { abiFilters += listOf("arm64-v8a") }

        externalNativeBuild {
            cmake { cFlags += listOf("-Wall", "-Wextra", "-Werror") }
        }
    }

    sourceSets["main"].jniLibs.setSrcDirs(listOf(generatedJniLibsDir.get().asFile))
    externalNativeBuild {
        cmake {
            path("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
        freeCompilerArgs += "-Xjvm-default=all"
    }

    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }
}

dependencies {
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20160810")
    androidTestImplementation("androidx.test.ext:junit:1.1.5")
    androidTestImplementation("androidx.test:runner:1.5.2")
}

val pdnReleaseVersion = Regex("#define PDN_VERSION \"([0-9.]+)\"")
    .find(rootProject.file("../src/proot/src/cli/proot.h").readText())!!.groupValues[1]
afterEvaluate {
    publishing {
        publications {
            create<MavenPublication>("release") {
                from(components["release"])
                groupId = "io.github.emerladd"
                artifactId = "chdn-engine"
                version = pdnReleaseVersion
                pom {
                    name.set("CHDN Android SDK")
                    description.set("Kernel chroot distribution manager and SDK for rooted ARM64 Android.")
                    url.set("https://github.com/EMERLADD/proot-distro-nolib")
                    licenses {
                        license {
                            name.set("MIT License (Android API)")
                            url.set("https://github.com/EMERLADD/proot-distro-nolib/blob/main/LICENSE")
                            distribution.set("repo")
                        }
                    }
                    developers {
                        developer {
                            id.set("EMERLADD")
                            name.set("EMERLADD")
                            url.set("https://github.com/EMERLADD")
                        }
                    }
                    scm {
                        connection.set("scm:git:https://github.com/EMERLADD/proot-distro-nolib.git")
                        developerConnection.set("scm:git:ssh://git@github.com/EMERLADD/proot-distro-nolib.git")
                        url.set("https://github.com/EMERLADD/proot-distro-nolib")
                    }
                }
            }
        }
        repositories {
            maven {
                name = "ChdnStaging"
                url = uri(rootProject.file("../build/maven/repository"))
            }
        }
    }
    val signingKey = providers.environmentVariable("CHDN_SIGNING_KEY").orNull
        ?: providers.environmentVariable("CHDN_SIGNING_KEY_FILE").orNull?.let { file(it).readText() }
    if (signingKey != null) {
        signing {
            useInMemoryPgpKeys(signingKey, providers.environmentVariable("CHDN_SIGNING_PASSWORD").orNull)
            sign(publishing.publications["release"])
        }
    }
}
