#include "webdav.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <netinet/in.h>
#include <new>
#include <string>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace webdav {

namespace {

constexpr size_t BUFFER_BYTES = 16 * 1024;
constexpr size_t MAX_HEADER_BYTES = 8 * 1024;
// Laengere Namen passen nicht in den gespeicherten Pfad eines Pads.
constexpr size_t MAX_NAME_BYTES = 115;
// So lange darf eine Verbindung schweigen, gezaehlt in Schritten von 250 ms.
constexpr int HEADER_TIMEOUT_STEPS = 12;
constexpr int BODY_TIMEOUT_STEPS = 60;
// Ein Upload ersetzt die Zieldatei erst, wenn er vollstaendig ist.
constexpr char UPLOAD_NAME[] = ".upload.tmp";

class Connection {
 public:
  Connection(int socket, const std::string& folder, char* buffer,
             const std::atomic<bool>& stop, Status& status)
      : socket_(socket), folder_(folder), buffer_(buffer), stop_(stop),
        status_(status) {}

  void handle();

 private:
  bool readHeader();
  std::string header(const char* name) const;
  size_t receive(char* data, size_t size, int timeoutSteps);
  size_t readRaw(char* data, size_t size);
  bool readLine(std::string& line);
  size_t readBody(char* data, size_t size);
  void discardBody();
  bool send(const char* data, size_t size);
  void respond(const char* status, const std::string& body = "",
               const char* type = "text/plain; charset=utf-8",
               const std::string& extraHeaders = "");
  bool parseName(const std::string& target, std::string& name) const;
  std::string path(const std::string& name) const { return folder_ + "/" + name; }
  bool fileInfo(const std::string& name, struct stat& info) const;

  void listFiles();
  void sendFile();
  void receiveFile();
  void moveFile();
  void deleteFile();
  void lockFile();

  const int socket_;
  const std::string& folder_;
  char* const buffer_;
  const std::atomic<bool>& stop_;
  Status& status_;

  std::string headers_;
  std::string method_;
  std::string target_;
  // Dekodierter Dateiname; leer fuer den Ordner selbst.
  std::string name_;
  // Hinter dem Kopf bereits empfangene Daten.
  std::string pending_;
  bool chunked_ = false;
  bool bodyFailed_ = false;
  uint64_t bodyLeft_ = 0;
  uint64_t bodySize_ = 0;
};

std::string decodeUrl(const std::string& text) {
  std::string result;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size() && isxdigit((unsigned char)text[i + 1]) &&
        isxdigit((unsigned char)text[i + 2])) {
      result += static_cast<char>(strtol(text.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
    } else {
      result += text[i];
    }
  }
  return result;
}

std::string encodeUrl(const std::string& text) {
  std::string result;
  for (const unsigned char c : text) {
    if (isalnum(c) || strchr("-_.~", c) != nullptr) {
      result += static_cast<char>(c);
    } else {
      char code[4];
      snprintf(code, sizeof(code), "%%%02X", c);
      result += code;
    }
  }
  return result;
}

std::string escapeXml(const std::string& text) {
  std::string result;
  for (const char c : text) {
    if (c == '&') result += "&amp;";
    else if (c == '<') result += "&lt;";
    else if (c == '>') result += "&gt;";
    else result += c;
  }
  return result;
}

// Beschreibt eine Datei oder mit leerem Namen den Ordner selbst.
std::string describe(const std::string& name, const struct stat& info) {
  char date[40] = "Thu, 01 Jan 1970 00:00:00 GMT";
  struct tm time = {};
  if (gmtime_r(&info.st_mtime, &time) != nullptr) {
    strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT", &time);
  }
  std::string xml = "<D:response><D:href>/" + encodeUrl(name) +
                    "</D:href><D:propstat><D:prop><D:displayname>" +
                    (name.empty() ? "Soundboard" : escapeXml(name)) +
                    "</D:displayname><D:getlastmodified>" + date +
                    "</D:getlastmodified>";
  if (name.empty()) {
    xml += "<D:resourcetype><D:collection/></D:resourcetype>";
  } else {
    xml += "<D:resourcetype/><D:getcontentlength>" +
           std::to_string(static_cast<long long>(info.st_size)) +
           "</D:getcontentlength>";
  }
  return xml +
         "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>";
}

const std::string XML_START = "<?xml version=\"1.0\" encoding=\"utf-8\"?>";
constexpr char XML_TYPE[] = "application/xml; charset=utf-8";

// Empfaengt mindestens ein Byte. 0 bedeutet Ende, Fehler oder Abbruch.
size_t Connection::receive(char* data, size_t size, int timeoutSteps) {
  for (int i = 0; i < timeoutSteps && !stop_; ++i) {
    const ssize_t count = recv(socket_, data, size, 0);
    if (count > 0) return count;
    if (count == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) return 0;
  }
  return 0;
}

bool Connection::send(const char* data, size_t size) {
  int idleSteps = 0;
  while (size > 0) {
    const ssize_t count = ::send(socket_, data, size, MSG_NOSIGNAL);
    if (count > 0) {
      data += count;
      size -= count;
      idleSteps = 0;
    } else if ((errno != EAGAIN && errno != EWOULDBLOCK) || stop_ ||
               ++idleSteps >= BODY_TIMEOUT_STEPS) {
      return false;
    }
  }
  return true;
}

void Connection::respond(const char* status, const std::string& body,
                         const char* type, const std::string& extraHeaders) {
  // Ungelesene Daten wuerden beim Schliessen die Antwort verwerfen.
  discardBody();
  std::string text = std::string("HTTP/1.1 ") + status +
                     "\r\nConnection: close\r\nContent-Length: " +
                     std::to_string(body.size()) + "\r\n" + extraHeaders;
  if (!body.empty()) text += std::string("Content-Type: ") + type + "\r\n";
  text += "\r\n";
  if (method_ != "HEAD") text += body;
  send(text.data(), text.size());
}

bool Connection::readHeader() {
  size_t end = std::string::npos;
  while ((end = headers_.find("\r\n\r\n")) == std::string::npos) {
    if (headers_.size() > MAX_HEADER_BYTES) return false;
    char data[512];
    const size_t count = receive(data, sizeof(data), HEADER_TIMEOUT_STEPS);
    if (count == 0) return false;
    headers_.append(data, count);
  }
  pending_ = headers_.substr(end + 4);
  headers_.resize(end + 2);

  const size_t methodEnd = headers_.find(' ');
  const size_t targetEnd = headers_.find(' ', methodEnd + 1);
  if (methodEnd == std::string::npos || targetEnd == std::string::npos ||
      targetEnd > headers_.find("\r\n")) {
    return false;
  }
  method_ = headers_.substr(0, methodEnd);
  target_ = headers_.substr(methodEnd + 1, targetEnd - methodEnd - 1);

  chunked_ = strcasecmp(header("Transfer-Encoding").c_str(), "chunked") == 0;
  if (!chunked_) {
    bodyLeft_ = bodySize_ = strtoull(header("Content-Length").c_str(), nullptr, 10);
  }
  return true;
}

std::string Connection::header(const char* name) const {
  const size_t length = strlen(name);
  size_t line = headers_.find("\r\n") + 2;
  while (line < headers_.size()) {
    const size_t end = headers_.find("\r\n", line);
    if (strncasecmp(headers_.c_str() + line, name, length) == 0 &&
        headers_[line + length] == ':') {
      const size_t value = headers_.find_first_not_of(" \t", line + length + 1);
      return headers_.substr(value, end - value);
    }
    line = end + 2;
  }
  return "";
}

size_t Connection::readRaw(char* data, size_t size) {
  if (pending_.empty()) return receive(data, size, BODY_TIMEOUT_STEPS);
  const size_t count = std::min(size, pending_.size());
  memcpy(data, pending_.data(), count);
  pending_.erase(0, count);
  return count;
}

bool Connection::readLine(std::string& line) {
  line.clear();
  char c;
  while (line.size() < 256 && readRaw(&c, 1) == 1) {
    if (c == '\n') return true;
    if (c != '\r') line += c;
  }
  return false;
}

// Fuellt den Puffer moeglichst ganz, damit in grossen Stuecken auf die Karte
// geschrieben wird. 0 bedeutet Ende oder mit bodyFailed_ Abbruch.
size_t Connection::readBody(char* data, size_t size) {
  size_t filled = 0;
  while (filled < size && !bodyFailed_) {
    if (bodyLeft_ == 0) {
      if (!chunked_) break;
      std::string line;
      if (!readLine(line)) {
        bodyFailed_ = true;
        break;
      }
      bodyLeft_ = strtoull(line.c_str(), nullptr, 16);
      if (bodyLeft_ == 0) {
        while (readLine(line) && !line.empty()) {}
        chunked_ = false;
        break;
      }
    }
    const size_t count =
        readRaw(data + filled, std::min<uint64_t>(size - filled, bodyLeft_));
    if (count == 0) {
      bodyFailed_ = true;
      break;
    }
    filled += count;
    bodyLeft_ -= count;
    // Jeder Block endet mit einer Leerzeile.
    std::string line;
    if (chunked_ && bodyLeft_ == 0 && !readLine(line)) bodyFailed_ = true;
  }
  return filled;
}

void Connection::discardBody() {
  while (readBody(buffer_, BUFFER_BYTES) > 0) {}
}

// Liest den Dateinamen aus Pfad oder vollstaendiger Adresse. Liefert false bei
// Unterordnern und unzulaessigen Namen.
bool Connection::parseName(const std::string& target, std::string& name) const {
  size_t start = target.find("://");
  start = target.find('/', start == std::string::npos ? 0 : start + 3);
  if (start == std::string::npos) return false;
  name = decodeUrl(target.substr(start, target.find_first_of("?#", start) - start));
  name.erase(0, name.find_first_not_of('/'));
  while (!name.empty() && name.back() == '/') name.pop_back();
  if (name.empty()) return true;
  if (name.size() > MAX_NAME_BYTES || name == "." || name == ".." ||
      name == UPLOAD_NAME) {
    return false;
  }
  for (const unsigned char c : name) {
    if (c < 32 || strchr("/\\:*?\"<>|", c) != nullptr) return false;
  }
  return true;
}

bool Connection::fileInfo(const std::string& name, struct stat& info) const {
  return stat(name.empty() ? folder_.c_str() : path(name).c_str(), &info) == 0 &&
         (name.empty() || S_ISREG(info.st_mode));
}

void Connection::listFiles() {
  struct stat info = {};
  if (!fileInfo(name_, info)) {
    respond("404 Not Found");
    return;
  }
  std::string xml =
      XML_START + "<D:multistatus xmlns:D=\"DAV:\">" + describe(name_, info);
  if (name_.empty() && header("Depth") != "0") {
    DIR* directory = opendir(folder_.c_str());
    if (directory != nullptr) {
      while (const dirent* entry = readdir(directory)) {
        const std::string name = entry->d_name;
        std::string checked;
        if (parseName("/" + encodeUrl(name), checked) && fileInfo(name, info)) {
          xml += describe(name, info);
        }
      }
      closedir(directory);
    }
  }
  respond("207 Multi-Status", xml + "</D:multistatus>", XML_TYPE);
}

void Connection::sendFile() {
  if (name_.empty()) {
    respond("200 OK",
            "Dies ist der Soundordner des Soundboards.\n\n"
            "Im Dateimanager oeffnen:\n"
            "Linux: webdav://192.168.4.1 (KDE) oder dav://192.168.4.1 (GNOME)\n"
            "Windows und Mac: http://192.168.4.1 als Netzlaufwerk verbinden\n");
    return;
  }
  struct stat info = {};
  const int file = fileInfo(name_, info) ? open(path(name_).c_str(), O_RDONLY) : -1;
  if (file < 0) {
    respond("404 Not Found");
    return;
  }
  discardBody();
  const std::string head =
      "HTTP/1.1 200 OK\r\nConnection: close\r\n"
      "Content-Type: application/octet-stream\r\nContent-Length: " +
      std::to_string(static_cast<long long>(info.st_size)) + "\r\n\r\n";
  bool ok = send(head.data(), head.size());
  while (ok && method_ == "GET") {
    const ssize_t count = read(file, buffer_, BUFFER_BYTES);
    if (count <= 0) break;
    ok = send(buffer_, count);
  }
  close(file);
}

void Connection::receiveFile() {
  if (name_.empty()) {
    respond("405 Method Not Allowed");
    return;
  }
  const std::string temporary = path(UPLOAD_NAME);
  const int file = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (file < 0) {
    respond("500 Internal Server Error");
    return;
  }
  if (strcasecmp(header("Expect").c_str(), "100-continue") == 0) {
    constexpr char proceed[] = "HTTP/1.1 100 Continue\r\n\r\n";
    send(proceed, sizeof(proceed) - 1);
  }

  status_.uploadPercent = 0;
  uint64_t received = 0;
  bool written = true;
  while (written) {
    const size_t count = readBody(buffer_, BUFFER_BYTES);
    if (count == 0) break;
    written = write(file, buffer_, count) == static_cast<ssize_t>(count);
    received += count;
    if (bodySize_ > 0) status_.uploadPercent = received * 100 / bodySize_;
  }
  written = close(file) == 0 && written;
  status_.uploadPercent = -1;

  if (!written || bodyFailed_) {
    unlink(temporary.c_str());
    if (!bodyFailed_) respond("507 Insufficient Storage");
    return;
  }
  struct stat info = {};
  const bool existed = fileInfo(name_, info);
  // FAT ersetzt beim Umbenennen keine vorhandene Datei.
  if (existed) unlink(path(name_).c_str());
  if (rename(temporary.c_str(), path(name_).c_str()) != 0) {
    unlink(temporary.c_str());
    respond("500 Internal Server Error");
    return;
  }
  // Manche Dateimanager legen vor dem Upload eine leere Datei an.
  if (received > 0) status_.filesReceived = status_.filesReceived + 1;
  respond(existed ? "204 No Content" : "201 Created");
}

void Connection::moveFile() {
  std::string newName;
  struct stat info = {};
  if (name_.empty() || !parseName(header("Destination"), newName) || newName.empty()) {
    respond("403 Forbidden");
    return;
  }
  if (!fileInfo(name_, info)) {
    respond("404 Not Found");
    return;
  }
  const bool sameFile = strcasecmp(name_.c_str(), newName.c_str()) == 0;
  const bool exists = !sameFile && fileInfo(newName, info);
  if (exists && header("Overwrite") == "F") {
    respond("412 Precondition Failed");
    return;
  }
  if (exists) unlink(path(newName).c_str());
  const bool moved = rename(path(name_).c_str(), path(newName).c_str()) == 0;
  respond(!moved ? "500 Internal Server Error"
          : exists ? "204 No Content" : "201 Created");
}

void Connection::deleteFile() {
  struct stat info = {};
  if (name_.empty()) {
    respond("403 Forbidden");
  } else if (!fileInfo(name_, info)) {
    respond("404 Not Found");
  } else {
    respond(unlink(path(name_).c_str()) == 0 ? "204 No Content"
                                             : "500 Internal Server Error");
  }
}

// Windows und macOS schreiben nur auf Laufwerke mit Sperren. Da die Anfragen
// nacheinander bearbeitet werden, genuegt eine Antwort ohne echte Sperre.
void Connection::lockFile() {
  static uint32_t counter = 0;
  char token[64];
  snprintf(token, sizeof(token), "opaquelocktoken:soundboard-%08lx",
           static_cast<unsigned long>(++counter));
  // Beim Verlaengern schickt der Client die vorhandene Kennung mit.
  std::string current = token;
  const std::string condition = header("If");
  const size_t start = condition.find("(<");
  const size_t end = condition.find('>', start);
  if (start != std::string::npos && end != std::string::npos) {
    current = condition.substr(start + 2, end - start - 2);
  }
  respond("200 OK",
          XML_START +
              "<D:prop xmlns:D=\"DAV:\"><D:lockdiscovery><D:activelock>"
              "<D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/>"
              "</D:lockscope><D:depth>0</D:depth><D:timeout>Second-3600</D:timeout>"
              "<D:locktoken><D:href>" + escapeXml(current) +
              "</D:href></D:locktoken></D:activelock></D:lockdiscovery></D:prop>",
          XML_TYPE, "Lock-Token: <" + current + ">\r\n");
}

void Connection::handle() {
  if (!readHeader()) return;
  if (method_ == "OPTIONS") {
    respond("200 OK", "", "",
            "DAV: 1, 2\r\nMS-Author-Via: DAV\r\nAllow: OPTIONS, GET, HEAD, PUT, "
            "DELETE, MOVE, PROPFIND, PROPPATCH, LOCK, UNLOCK\r\n");
    return;
  }
  if (!parseName(target_, name_)) {
    const bool reading = method_ == "PROPFIND" || method_ == "GET" || method_ == "HEAD";
    respond(reading ? "404 Not Found" : "403 Forbidden");
    return;
  }

  if (method_ == "PROPFIND") listFiles();
  else if (method_ == "GET" || method_ == "HEAD") sendFile();
  else if (method_ == "PUT") receiveFile();
  else if (method_ == "MOVE") moveFile();
  else if (method_ == "DELETE") deleteFile();
  else if (method_ == "LOCK") lockFile();
  else if (method_ == "UNLOCK") respond("204 No Content");
  else if (method_ == "MKCOL") respond("403 Forbidden");
  else if (method_ == "PROPPATCH") {
    // Zeitstempel und Attribute werden angenommen, aber nicht gespeichert.
    respond("207 Multi-Status",
            XML_START + "<D:multistatus xmlns:D=\"DAV:\"><D:response><D:href>/" +
                encodeUrl(name_) +
                "</D:href><D:propstat><D:prop/><D:status>HTTP/1.1 200 OK</D:status>"
                "</D:propstat></D:response></D:multistatus>",
            XML_TYPE);
  } else {
    respond("501 Not Implemented");
  }
}

}  // namespace

bool serve(const char* folder, uint16_t port, const std::atomic<bool>& stop,
           Status& status) {
  const std::string root = folder;
  const std::unique_ptr<char[]> buffer(new (std::nothrow) char[BUFFER_BYTES]);
  const int listener = socket(AF_INET, SOCK_STREAM, 0);
  if (!buffer || listener < 0) {
    if (listener >= 0) close(listener);
    return false;
  }
  const int enable = 1;
  setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
  // Kurze Wartezeiten, damit stop schnell bemerkt wird.
  timeval timeout = {};
  timeout.tv_usec = 250 * 1000;
  setsockopt(listener, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = htons(port);
  if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
      listen(listener, 5) != 0) {
    close(listener);
    return false;
  }

  unlink((root + "/" + UPLOAD_NAME).c_str());
  while (!stop) {
    const int client = accept(listener, nullptr, nullptr);
    if (client < 0) {
      // Echte Fehler wuerden sonst ohne Pause wiederholt.
      if (errno != EAGAIN && errno != EWOULDBLOCK) usleep(50 * 1000);
      continue;
    }
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    Connection(client, root, buffer.get(), stop, status).handle();
    shutdown(client, SHUT_WR);
    close(client);
  }
  close(listener);
  return true;
}

}  // namespace webdav
