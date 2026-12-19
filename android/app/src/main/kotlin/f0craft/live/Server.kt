package f0craft.live

import android.annotation.SuppressLint
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.net.HttpRetryException
import java.net.URL
import java.net.URLEncoder
import java.security.MessageDigest
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import java.util.UUID
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SSLContext
import javax.net.ssl.X509TrustManager

/** The server can't be used now; the message says why. */
class Away(message: String) : IOException(message)
/** The server answered, and said no. */
class Refused(val status: Int, message: String) : IOException(message)

/**
 * The player's own server (api/login.py). Its [code] is the start of its certificate's SHA-256, and the
 * password: the certificate is checked against the code before the password is sent, so nothing else is trusted.
 */
class Server(val host: String, val port: Int, val code: String) {
    @SuppressLint("CustomX509TrustManager")  // stricter than the usual one: a single certificate will do
    private val pin = object : X509TrustManager {
        override fun checkServerTrusted(chain: Array<X509Certificate>, type: String) {
            if (base32(MessageDigest.getInstance("SHA-256").digest(chain[0].encoded).copyOf(10)) != code.take(16)) throw CertificateException("another server")
        }
        override fun checkClientTrusted(chain: Array<X509Certificate>, type: String) = throw CertificateException("not a server")
        override fun getAcceptedIssuers() = emptyArray<X509Certificate>()
    }
    private val sockets = SSLContext.getInstance("TLS").apply { init(null, arrayOf(pin), null) }.socketFactory

    private fun <T> ask(method: String, path: String, type: String? = null, body: List<() -> InputStream> = emptyList(), length: Long = 0, wait: Int = 120_000, use: (HttpsURLConnection) -> T): T {
        val c = URL("https", host, port, "/api/v1$path").openConnection() as HttpsURLConnection
        try {
            c.sslSocketFactory = sockets
            c.setHostnameVerifier { _, _ -> true }  // the certificate itself is the name
            c.requestMethod = method
            c.connectTimeout = 4000
            c.readTimeout = wait
            c.instanceFollowRedirects = false  // the password goes nowhere else
            c.setRequestProperty("Authorization", "Bearer ${code.drop(16)}")
            if (type != null) {
                c.doOutput = true
                c.setRequestProperty("Content-Type", type)
                c.setFixedLengthStreamingMode(length)
                c.outputStream.use { o -> for (b in body) b().use { it.copyTo(o) } }
            }
            val status = c.responseCode
            if (status == 401) throw Away(NOT_ACCEPTED)
            if (status !in 200..299) {
                val said = c.errorStream?.use { String(it.readBytes()) } ?: ""
                throw Refused(status, runCatching { JSONObject(said).getString("detail") }.getOrDefault("The server answered $status."))
            }
            return use(c)
        } catch (e: Refused) { throw e
        } catch (e: Away) { throw e
        } catch (e: HttpRetryException) { throw Away(NOT_ACCEPTED)  // a 401 while sending a file
        } catch (e: IOException) {
            if (generateSequence<Throwable>(e) { it.cause }.any { it is CertificateException }) throw Away("$host isn't the server this code is from.")
            throw Away("The server $host isn't answering.")
        } finally { c.disconnect() }
    }

    fun get(path: String) = ask("GET", path) { c -> JSONObject(c.inputStream.use { String(it.readBytes()) }) }

    fun post(path: String, json: JSONObject, wait: Int = 120_000): JSONObject {
        val b = json.toString().toByteArray()
        return ask("POST", path, "application/json", listOf { b.inputStream() }, b.size.toLong(), wait) { c -> JSONObject(c.inputStream.use { String(it.readBytes()) }) }
    }

    /** A song's file; the server takes its title from [name]. */
    fun import(file: File, name: String): JSONObject {
        val edge = "f0craft-${UUID.randomUUID()}"
        val safe = name.map { if (it == '"' || it == '\\' || it < ' ') '_' else it }.joinToString("")
        val head = "--$edge\r\nContent-Disposition: form-data; name=\"file\"; filename=\"$safe\"\r\nContent-Type: application/octet-stream\r\n\r\n".toByteArray()
        val tail = "\r\n--$edge--\r\n".toByteArray()
        return ask("POST", "/songs/import", "multipart/form-data; boundary=$edge", listOf({ head.inputStream() }, { file.inputStream() }, { tail.inputStream() }), head.size + file.length() + tail.size) { c ->
            JSONObject(c.inputStream.use { String(it.readBytes()) })
        }
    }

    /** Into [to], whole or not at all. [step] is called as it goes, and may throw to stop. */
    fun fetch(path: String, to: File, step: () -> Unit) = ask("GET", path) { c ->
        val part = File(to.path + ".part")
        try {
            val n = part.outputStream().use { o -> c.inputStream.use { i ->
                val b = ByteArray(1 shl 16)
                var sum = 0L
                while (true) { step(); val k = i.read(b); if (k < 0) break; o.write(b, 0, k); sum += k }
                sum
            }.also { o.fd.sync() } }
            if (n != c.contentLengthLong || !part.renameTo(to)) throw IOException("cut off")
        } finally { part.delete() }
    }

    companion object {
        const val NOT_ACCEPTED = "The server doesn't accept this code. Run ./f0craft code there to see the right one, and connect again."

        /** Address and code as a person types them; throws [Unreadable] if they can't be right. */
        fun of(address: String, code: String): Server {
            val a = address.trim().removePrefix("https://").trimEnd('/')
            val host = a.substringBefore(':')
            val port = if (':' in a) a.substringAfter(':').toIntOrNull() ?: 0 else 8000
            if (!Regex("[A-Za-z0-9.-]+").matches(host) || port !in 1..65535) throw Unreadable("The address is a name or number such as 192.168.1.20.")
            val c = code.filter { !it.isWhitespace() && it != '-' }.lowercase()
            if (!Regex("[a-z2-7]{32}").matches(c)) throw Unreadable("The code has 32 letters and digits. Run ./f0craft code on the server to see it.")
            return Server(host, port, c)
        }
        fun query(s: String): String = URLEncoder.encode(s, "UTF-8")
        private fun base32(b: ByteArray): String {  // of 10 bytes: 16 letters, none left over
            val bits = b.joinToString("") { (it.toInt() and 255).toString(2).padStart(8, '0') }
            return bits.chunked(5).joinToString("") { "abcdefghijklmnopqrstuvwxyz234567"[it.toInt(2)].toString() }
        }
    }
}
