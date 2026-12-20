package id.or.oo.chdn.engine

import java.io.File

interface ChdnHost {
    val nativeLibDir: File
    val prefixDir: File
    val homeDir: File
    val packageName: String
    val cacheDir: File
    val suBinary: File get() = File("/system/bin/su")
}
