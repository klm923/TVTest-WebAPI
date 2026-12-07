/*
	TVTest プラグインサンプル

	Web API

	LAN 内のブラウザからチャンネル切替と音量操作を行うための
	REST + SSE サーバーを提供します。

	・HTTP/1.1 の最小実装 (Winsock)
	・JSON の生成と簡易パース
	・Bearer トークン / X-Api-Token / クエリ token による認証
	・チャンネル変更などの状態通知を Server-Sent Events で配信
*/


#define _CRT_RAND_S

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <shlwapi.h>
#include <process.h>
#include <stdlib.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#define TVTEST_PLUGIN_CLASS_IMPLEMENT
#include "TVTestPlugin.h"
#include "resource.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ws2_32.lib")


namespace {

constexpr int DEFAULT_PORT = 8765;
constexpr int MAX_SSE_CLIENTS = 32;
constexpr int REQUEST_TIMEOUT_MS = 10000;
constexpr size_t MAX_HEADER_SIZE = 16 * 1024;
constexpr size_t MAX_BODY_SIZE = 64 * 1024;
constexpr UINT WM_WEBAPI_REQUEST = WM_APP + 0x51;
constexpr UINT WM_WEBAPI_NOTIFY = WM_APP + 0x52;


// UTF-8 文字列に変換する
std::string Utf8Encode(const std::wstring &Text)
{
	if (Text.empty())
		return std::string();
	const int Length = ::WideCharToMultiByte(
		CP_UTF8, 0, Text.c_str(), static_cast<int>(Text.size()),
		nullptr, 0, nullptr, nullptr);
	if (Length <= 0)
		return std::string();
	std::string Result(static_cast<size_t>(Length), '\0');
	::WideCharToMultiByte(
		CP_UTF8, 0, Text.c_str(), static_cast<int>(Text.size()),
		&Result[0], Length, nullptr, nullptr);
	return Result;
}


// UTF-8 文字列からワイド文字列に変換する
std::wstring Utf8Decode(const std::string &Text)
{
	if (Text.empty())
		return std::wstring();
	const int Length = ::MultiByteToWideChar(
		CP_UTF8, 0, Text.c_str(), static_cast<int>(Text.size()),
		nullptr, 0);
	if (Length <= 0)
		return std::wstring();
	std::wstring Result(static_cast<size_t>(Length), L'\0');
	::MultiByteToWideChar(
		CP_UTF8, 0, Text.c_str(), static_cast<int>(Text.size()),
		&Result[0], Length);
	return Result;
}


// UTF-8 のコードポイントを追加する
void AppendUtf8(std::string &Out, unsigned int CodePoint)
{
	if (CodePoint <= 0x7F) {
		Out += static_cast<char>(CodePoint);
	} else if (CodePoint <= 0x7FF) {
		Out += static_cast<char>(0xC0 | (CodePoint >> 6));
		Out += static_cast<char>(0x80 | (CodePoint & 0x3F));
	} else if (CodePoint <= 0xFFFF) {
		Out += static_cast<char>(0xE0 | (CodePoint >> 12));
		Out += static_cast<char>(0x80 | ((CodePoint >> 6) & 0x3F));
		Out += static_cast<char>(0x80 | (CodePoint & 0x3F));
	} else {
		Out += static_cast<char>(0xF0 | (CodePoint >> 18));
		Out += static_cast<char>(0x80 | ((CodePoint >> 12) & 0x3F));
		Out += static_cast<char>(0x80 | ((CodePoint >> 6) & 0x3F));
		Out += static_cast<char>(0x80 | (CodePoint & 0x3F));
	}
}


// JSON の文字列を追加する
void AppendJsonString(std::string &Out, const std::string &Utf8Text)
{
	Out += '"';
	for (const unsigned char c : Utf8Text) {
		switch (c) {
		case '"':  Out += "\\\""; break;
		case '\\': Out += "\\\\"; break;
		case '\b': Out += "\\b";  break;
		case '\f': Out += "\\f";  break;
		case '\n': Out += "\\n";  break;
		case '\r': Out += "\\r";  break;
		case '\t': Out += "\\t";  break;
		default:
			if (c < 0x20) {
				char Buffer[8];
				std::snprintf(Buffer, sizeof(Buffer), "\\u%04x", static_cast<unsigned int>(c));
				Out += Buffer;
			} else {
				Out += static_cast<char>(c);
			}
			break;
		}
	}
	Out += '"';
}

void AppendJsonString(std::string &Out, const std::wstring &Text)
{
	AppendJsonString(Out, Utf8Encode(Text));
}


// 整数を文字列にする
std::string IntToString(long long Value)
{
	char Buffer[32];
	std::snprintf(Buffer, sizeof(Buffer), "%lld", Value);
	return std::string(Buffer);
}


// 前後の空白を除去する
std::string Trim(const std::string &Text)
{
	size_t Begin = 0;
	size_t End = Text.size();
	while (Begin < End && static_cast<unsigned char>(Text[Begin]) <= ' ')
		Begin++;
	while (End > Begin && static_cast<unsigned char>(Text[End - 1]) <= ' ')
		End--;
	return Text.substr(Begin, End - Begin);
}


// 小文字に変換する
std::string ToLower(const std::string &Text)
{
	std::string Result = Text;
	for (char &c : Result) {
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	}
	return Result;
}


// 大文字小文字を無視して前方一致するか
bool StartsWithNoCase(const std::string &Text, const char *Prefix)
{
	const size_t Length = std::strlen(Prefix);
	if (Text.size() < Length)
		return false;
	for (size_t i = 0; i < Length; i++) {
		char c = Text[i];
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
		char p = Prefix[i];
		if (p >= 'A' && p <= 'Z')
			p = static_cast<char>(p - 'A' + 'a');
		if (c != p)
			return false;
	}
	return true;
}


// 定数時間で文字列を比較する
bool SecureEqual(const std::string &A, const std::string &B)
{
	if (A.size() != B.size())
		return false;
	unsigned char Diff = 0;
	for (size_t i = 0; i < A.size(); i++)
		Diff |= static_cast<unsigned char>(A[i] ^ B[i]);
	return Diff == 0;
}


// パーセントエンコードをデコードする
std::string UrlDecode(const std::string &Text)
{
	std::string Result;
	Result.reserve(Text.size());
	for (size_t i = 0; i < Text.size(); i++) {
		const char c = Text[i];
		if (c == '+') {
			Result += ' ';
		} else if (c == '%' && i + 2 < Text.size()
				&& std::isxdigit(static_cast<unsigned char>(Text[i + 1]))
				&& std::isxdigit(static_cast<unsigned char>(Text[i + 2]))) {
			auto HexValue = [](char h) -> int {
				if (h >= '0' && h <= '9') return h - '0';
				if (h >= 'a' && h <= 'f') return h - 'a' + 10;
				return h - 'A' + 10;
			};
			Result += static_cast<char>(
				(HexValue(Text[i + 1]) << 4) | HexValue(Text[i + 2]));
			i += 2;
		} else {
			Result += c;
		}
	}
	return Result;
}


// クエリ文字列を解析する
void ParseQuery(const std::string &Query, std::map<std::string, std::string> &Params)
{
	size_t Begin = 0;
	while (Begin <= Query.size()) {
		const size_t Amp = Query.find('&', Begin);
		const std::string Pair =
			Query.substr(Begin, Amp == std::string::npos ? std::string::npos : Amp - Begin);
		if (!Pair.empty()) {
			const size_t Eq = Pair.find('=');
			if (Eq == std::string::npos) {
				Params[UrlDecode(Pair)] = std::string();
			} else {
				Params[UrlDecode(Pair.substr(0, Eq))] = UrlDecode(Pair.substr(Eq + 1));
			}
		}
		if (Amp == std::string::npos)
			break;
		Begin = Amp + 1;
	}
}


// JSON の文字列を解析する
bool ParseJsonString(const std::string &Text, size_t &Pos, std::string &Out)
{
	if (Pos >= Text.size() || Text[Pos] != '"')
		return false;
	Pos++;
	Out.clear();
	while (Pos < Text.size()) {
		const char c = Text[Pos++];
		if (c == '"')
			return true;
		if (c == '\\') {
			if (Pos >= Text.size())
				return false;
			const char Escape = Text[Pos++];
			switch (Escape) {
			case '"':  Out += '"';  break;
			case '\\': Out += '\\'; break;
			case '/':  Out += '/';  break;
			case 'b':  Out += '\b'; break;
			case 'f':  Out += '\f'; break;
			case 'n':  Out += '\n'; break;
			case 'r':  Out += '\r'; break;
			case 't':  Out += '\t'; break;
			case 'u':
				{
					if (Pos + 4 > Text.size())
						return false;
					unsigned int CodePoint = 0;
					for (int i = 0; i < 4; i++) {
						const char h = Text[Pos++];
						CodePoint <<= 4;
						if (h >= '0' && h <= '9')
							CodePoint |= static_cast<unsigned int>(h - '0');
						else if (h >= 'a' && h <= 'f')
							CodePoint |= static_cast<unsigned int>(h - 'a' + 10);
						else if (h >= 'A' && h <= 'F')
							CodePoint |= static_cast<unsigned int>(h - 'A' + 10);
						else
							return false;
					}
					if (CodePoint >= 0xD800 && CodePoint <= 0xDBFF
							&& Pos + 6 <= Text.size()
							&& Text[Pos] == '\\' && Text[Pos + 1] == 'u') {
						const size_t Save = Pos;
						Pos += 2;
						unsigned int Low = 0;
						bool Valid = true;
						for (int i = 0; i < 4; i++) {
							const char h = Text[Pos++];
							Low <<= 4;
							if (h >= '0' && h <= '9')
								Low |= static_cast<unsigned int>(h - '0');
							else if (h >= 'a' && h <= 'f')
								Low |= static_cast<unsigned int>(h - 'a' + 10);
							else if (h >= 'A' && h <= 'F')
								Low |= static_cast<unsigned int>(h - 'A' + 10);
							else {
								Valid = false;
								break;
							}
						}
						if (Valid && Low >= 0xDC00 && Low <= 0xDFFF) {
							CodePoint = 0x10000
								+ ((CodePoint - 0xD800) << 10)
								+ (Low - 0xDC00);
						} else {
							Pos = Save;
						}
					}
					AppendUtf8(Out, CodePoint);
				}
				break;
			default:
				return false;
			}
		} else {
			Out += c;
		}
	}
	return false;
}


// フラットな JSON オブジェクトを解析する
bool ParseJsonObject(const std::string &Text, std::map<std::string, std::string> &Out)
{
	size_t Pos = 0;
	auto SkipSpaces = [&]() {
		while (Pos < Text.size() && static_cast<unsigned char>(Text[Pos]) <= ' ')
			Pos++;
	};

	SkipSpaces();
	if (Pos >= Text.size() || Text[Pos] != '{')
		return false;
	Pos++;

	for (;;) {
		SkipSpaces();
		if (Pos < Text.size() && Text[Pos] == '}') {
			Pos++;
			break;
		}
		if (Pos >= Text.size() || Text[Pos] != '"')
			return false;

		std::string Key;
		if (!ParseJsonString(Text, Pos, Key))
			return false;

		SkipSpaces();
		if (Pos >= Text.size() || Text[Pos] != ':')
			return false;
		Pos++;
		SkipSpaces();

		std::string Value;
		if (Pos < Text.size() && Text[Pos] == '"') {
			if (!ParseJsonString(Text, Pos, Value))
				return false;
		} else if (Pos < Text.size() && (Text[Pos] == '{' || Text[Pos] == '[')) {
			const size_t Start = Pos;
			int Depth = 0;
			do {
				if (Text[Pos] == '{' || Text[Pos] == '[')
					Depth++;
				else if (Text[Pos] == '}' || Text[Pos] == ']')
					Depth--;
				Pos++;
			} while (Pos < Text.size() && Depth > 0);
			Value = Text.substr(Start, Pos - Start);
		} else {
			const size_t Start = Pos;
			while (Pos < Text.size() && Text[Pos] != ',' && Text[Pos] != '}')
				Pos++;
			Value = Trim(Text.substr(Start, Pos - Start));
		}
		Out[Key] = Value;

		SkipSpaces();
		if (Pos < Text.size() && Text[Pos] == ',') {
			Pos++;
			continue;
		}
		if (Pos < Text.size() && Text[Pos] == '}') {
			Pos++;
			break;
		}
		return false;
	}
	return true;
}


// 整数を解析する
bool ParseInt(const std::string &Text, int *pValue)
{
	const std::string Trimmed = Trim(Text);
	if (Trimmed.empty())
		return false;
	char *pEnd = nullptr;
	const long Value = std::strtol(Trimmed.c_str(), &pEnd, 10);
	if (pEnd == Trimmed.c_str() || *pEnd != '\0')
		return false;
	*pValue = static_cast<int>(Value);
	return true;
}


// 真偽値を解析する
bool ParseBool(const std::string &Text, bool *pValue)
{
	const std::string Lower = ToLower(Trim(Text));
	if (Lower == "true" || Lower == "1" || Lower == "yes" || Lower == "on") {
		*pValue = true;
		return true;
	}
	if (Lower == "false" || Lower == "0" || Lower == "no" || Lower == "off" || Lower.empty()) {
		*pValue = false;
		return true;
	}
	return false;
}


// チューニング空間の種類を文字列にする
const char *SpaceTypeName(TVTest::TuningSpaceType Type)
{
	switch (Type) {
	case TVTest::TUNINGSPACE_TERRESTRIAL: return "terrestrial";
	case TVTest::TUNINGSPACE_BS:          return "bs";
	case TVTest::TUNINGSPACE_110CS:       return "cs";
	default:                              return "unknown";
	}
}


// HTTP リクエスト/レスポンス
struct ApiRequest
{
	std::string Method;
	std::string Path;
	std::map<std::string, std::string> Query;
	std::map<std::string, std::string> Headers;
	std::string Body;
	std::map<std::string, std::string> Params;

	// レスポンス
	int Status = 200;
	std::string ContentType = "application/json; charset=utf-8";
	std::string ResponseBody;
	std::string ExtraHeaders;
};


void SetError(ApiRequest &Request, int Status, const std::string &Message)
{
	Request.Status = Status;
	Request.ContentType = "application/json; charset=utf-8";
	Request.ResponseBody = "{\"error\":";
	AppendJsonString(Request.ResponseBody, Message);
	Request.ResponseBody += "}";
}


std::string GetParam(const ApiRequest &Request, const char *Name)
{
	auto It = Request.Params.find(Name);
	if (It != Request.Params.end() && !It->second.empty())
		return It->second;
	It = Request.Query.find(Name);
	if (It != Request.Query.end())
		return It->second;
	return std::string();
}


// トークンを生成する
std::wstring GenerateToken()
{
	static const char Hex[] = "0123456789abcdef";
	unsigned char Bytes[16];
	for (int i = 0; i < 16; i += 4) {
		unsigned int Value = 0;
		if (::rand_s(&Value) != 0)
			Value = ::GetTickCount() ^ static_cast<unsigned int>(i * 0x9E3779B9U);
		std::memcpy(Bytes + i, &Value, 4);
	}
	std::string Text;
	for (const unsigned char b : Bytes) {
		Text += Hex[b >> 4];
		Text += Hex[b & 0x0F];
	}
	return Utf8Decode(Text);
}


// 組み込みの Web UI
const char *const INDEX_HTML = R"HTML(<!DOCTYPE html>
<html lang="ja">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>TVTest Remote</title>
<style>
:root{color-scheme:dark}
*{box-sizing:border-box}
body{margin:0;background:#101216;color:#e8eaed;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,"Hiragino Kaku Gothic ProN","Meiryo",sans-serif}
#app{max-width:720px;margin:0 auto;padding:12px 12px 32px}
header{display:flex;align-items:center;gap:10px;padding:8px 4px 12px}
h1{font-size:18px;margin:0;font-weight:600;flex:1}
.dot{width:10px;height:10px;border-radius:50%;background:#555;flex:none}
.dot.on{background:#39d98a;box-shadow:0 0 8px #39d98a}
.dot.off{background:#e05c5c}
.card{background:#1a1e24;border:1px solid #2a3038;border-radius:12px;padding:12px;margin-bottom:12px}
.now-driver{color:#8b96a5;font-size:12px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.now-channel{font-size:26px;font-weight:700;margin:4px 0;word-break:break-all}
.now-service{color:#a8b3c2;font-size:14px;min-height:18px}
.row{display:flex;align-items:center;gap:10px;margin:10px 0}
.row:first-child{margin-top:0}
label{color:#8b96a5;font-size:13px;flex:none;width:86px}
label.narrow{width:auto}
select,input[type=text]{flex:1;min-width:0;background:#0e1116;color:#e8eaed;border:1px solid #333b46;border-radius:9px;padding:10px;font-size:15px}
button{background:#2a313b;color:#e8eaed;border:1px solid #3a434f;border-radius:8px;padding:8px 12px;font-size:15px;cursor:pointer}
button:active{transform:scale(.98)}
button.primary{background:#2f6fed;border-color:#2f6fed;width:100%;margin-top:10px}
button.small{padding:8px 10px;font-size:13px}
button.wide{flex:1}
button.active{background:#c0392b;border-color:#c0392b}
button.on{background:#2f6fed;border-color:#2f6fed}
.channels{display:grid;grid-template-columns:repeat(auto-fill,minmax(96px,1fr));gap:8px;margin-top:12px;max-height:33vh;overflow:auto}
.ch{width:100%;min-height:52px;padding:8px 6px;font-size:13px;line-height:1.25;overflow:hidden}
.ch.current{background:#2f6fed;border-color:#2f6fed}
.ch.disabled{opacity:.45}
.value{width:38px;text-align:right;font-variant-numeric:tabular-nums;color:#a8b3c2}
input[type=range]{flex:1;accent-color:#2f6fed}
.overlay{position:fixed;inset:0;background:rgba(0,0,0,.72);display:flex;align-items:center;justify-content:center;padding:20px;z-index:10}
.overlay.hidden{display:none}
.overlay .card{width:100%;max-width:420px}
.overlay h2{font-size:18px;margin:0 0 8px}
.overlay p{color:#a8b3c2;font-size:13px;line-height:1.5}
.overlay input{width:100%;margin:8px 0}
</style>
</head>
<body>
<div id="app">
	<header>
		<h1>TVTest Remote</h1>
		<span id="conn" class="dot off" title="SSE"></span>
	</header>
	<section class="card">
		<div class="now-driver" id="nowDriver">-</div>
		<div class="now-channel" id="nowChannel">-</div>
		<div class="now-service" id="nowService"></div>
	</section>
	<section class="card">
		<div class="row">
			<label>BonDriver</label>
			<select id="driver"></select>
			<button id="refresh" class="small">更新</button>
		</div>
		<div class="row">
			<label>放送波</label>
			<select id="space"></select>
		</div>
		<div id="channels" class="channels"></div>
	</section>
	<section class="card">
		<div class="row">
			<button id="down" class="wide">◀ 前へ</button>
			<button id="up" class="wide">次へ ▶</button>
		</div>
		<div class="row">
			<label>音量</label>
			<input id="volume" type="range" min="0" max="100" step="1">
			<span id="volLabel" class="value">-</span>
		</div>
		<div class="row">
			<button id="mute" class="wide">ミュート</button>
			<button id="caption" class="wide">字幕</button>
		</div>
		<div class="row">
			<label class="narrow">倍率</label>
			<button id="size25" class="wide" title="放送画面の 25%">25</button>
			<button id="size50" class="wide" title="放送画面の 50%">50</button>
			<button id="size100" class="wide" title="放送画面の 100%">100</button>
			<button id="sizeFull" class="wide" title="全画面表示">全</button>
		</div>
	</section>
</div>
<div id="tokenOverlay" class="overlay hidden">
	<div class="card">
		<h2>API トークン</h2>
		<p>TVTest のプラグイン設定に表示されているトークンを入力してください。</p>
		<input id="tokenInput" type="text" autocomplete="off" spellcheck="false" placeholder="32 桁の 16 進数">
		<button id="tokenSave" class="primary">接続</button>
	</div>
</div>
<script>
(function(){
"use strict";
var $ = function(id){ return document.getElementById(id); };
var token = localStorage.getItem("tvtest_token") || "";
var drivers = [];
var spaces = [];
var lastStatus = null;
var es = null;

function api(path, options){
	var opt = Object.assign({}, options || {});
	opt.headers = Object.assign({"X-Api-Token": token}, opt.headers || {});
	if (opt.body) opt.headers["Content-Type"] = "application/json";
	return fetch(path, opt).then(function(r){
		if (r.status === 401){ showToken(); throw new Error("認証が必要です"); }
		if (!r.ok) return r.text().then(function(t){ throw new Error(t || ("HTTP " + r.status)); });
		return r.json();
	});
}

function showToken(){
	$("tokenOverlay").classList.remove("hidden");
	$("tokenInput").value = token;
}

function setConn(on){
	$("conn").className = "dot " + (on ? "on" : "off");
}

function typeLabel(t){
	return t === "terrestrial" ? "地デジ" : t === "bs" ? "BS" : t === "cs" ? "CS" : t;
}

function channelKey(s){
	if (!s || !s.channel) return "";
	return s.driver + "/" + s.channel.space + "/" + s.channel.index;
}

function applyStatus(s){
	var previousKey = channelKey(lastStatus);
	var changed = previousKey !== channelKey(s);
	lastStatus = s;
	$("nowDriver").textContent = s.driver || "(BonDriver 未接続)";
	if (s.channel){
		$("nowChannel").textContent = s.channel.name || ("チャンネル " + s.channel.index);
		$("nowService").textContent = s.service ? s.service.name : "";
	} else {
		$("nowChannel").textContent = "(チャンネル未選択)";
		$("nowService").textContent = "";
	}
	if (typeof s.volume === "number"){
		$("volume").value = String(s.volume);
		$("volLabel").textContent = String(s.volume);
	}
	$("mute").classList.toggle("active", !!s.mute);
	if (s.window){
		var fullscreen = !!s.window.fullscreen;
		var zoom = typeof s.window.zoom === "number" ? s.window.zoom : 0;
		$("size25").classList.toggle("on", !fullscreen && zoom === 25);
		$("size50").classList.toggle("on", !fullscreen && zoom === 50);
		$("size100").classList.toggle("on", !fullscreen && zoom === 100);
		$("sizeFull").classList.toggle("on", fullscreen);
	}
	if (s.caption){
		var caption = !!s.caption.enabled;
		$("caption").classList.toggle("on", caption);
		$("caption").textContent = caption ? "字幕 ON" : "字幕 OFF";
	}
	if (changed && s.driver === $("driver").value && spaces.length){
		var sel = $("space");
		var found = false;
		for (var i = 0; i < spaces.length; i++){
			if (s.channel && spaces[i].index === s.channel.space){
				sel.value = String(spaces[i].index);
				found = true;
				break;
			}
		}
		if (found) renderChannels();
	}
	highlight();
}

function isCurrentChannel(space, ch){
	return lastStatus && lastStatus.driver === $("driver").value
		&& lastStatus.channel
		&& lastStatus.channel.space === space
		&& lastStatus.channel.index === ch.index;
}

function renderSpaces(){
	var sel = $("space");
	sel.innerHTML = "";
	spaces.forEach(function(sp){
		var o = document.createElement("option");
		o.value = String(sp.index);
		o.textContent = sp.name + " (" + typeLabel(sp.type) + ")";
		sel.appendChild(o);
	});
	if (lastStatus && lastStatus.channel && lastStatus.driver === $("driver").value){
		for (var i = 0; i < spaces.length; i++){
			if (spaces[i].index === lastStatus.channel.space){
				sel.value = String(spaces[i].index);
				break;
			}
		}
	}
	renderChannels();
}

function renderChannels(){
	var box = $("channels");
	box.innerHTML = "";
	var index = Number($("space").value);
	var sp = null;
	for (var i = 0; i < spaces.length; i++){
		if (spaces[i].index === index){ sp = spaces[i]; break; }
	}
	if (!sp) return;
	sp.channels.forEach(function(ch){
		var b = document.createElement("button");
		b.className = "ch";
		b.textContent = ch.name || ("ch " + ch.index);
		if (ch.disabled){ b.classList.add("disabled"); b.disabled = true; }
		if (isCurrentChannel(sp.index, ch)) b.classList.add("current");
		b.onclick = function(){ selectChannel(sp.index, ch); };
		box.appendChild(b);
	});
}

function highlight(){
	var buttons = $("channels").children;
	var spIndex = Number($("space").value);
	for (var i = 0; i < buttons.length; i++){
		buttons[i].classList.remove("current");
	}
	if (!lastStatus || !lastStatus.channel) return;
	if (lastStatus.driver !== $("driver").value) return;
	if (lastStatus.channel.space !== spIndex) return;
	var sp = null;
	for (var j = 0; j < spaces.length; j++){
		if (spaces[j].index === spIndex){ sp = spaces[j]; break; }
	}
	if (!sp) return;
	for (var k = 0; k < sp.channels.length && k < buttons.length; k++){
		if (sp.channels[k].index === lastStatus.channel.index){
			buttons[k].classList.add("current");
			break;
		}
	}
}

function selectChannel(space, ch){
	var body = {driver: $("driver").value, space: space, channel: ch.index};
	if (ch.serviceId) body.serviceId = ch.serviceId;
	api("/api/v1/channel", {method:"POST", body: JSON.stringify(body)})
		.catch(function(e){ alert("チャンネルを切り替えられませんでした。\n" + e.message); });
}

function loadChannels(driver){
	if (!driver){ spaces = []; renderSpaces(); return Promise.resolve(); }
	return api("/api/v1/channels?driver=" + encodeURIComponent(driver)).then(function(c){
		spaces = c.spaces || [];
		renderSpaces();
	}).catch(function(e){
		spaces = [];
		renderSpaces();
		throw e;
	});
}

function loadDrivers(){
	return api("/api/v1/drivers").then(function(d){
		drivers = d.drivers || [];
		var sel = $("driver");
		sel.innerHTML = "";
		drivers.forEach(function(x){
			var o = document.createElement("option");
			o.value = x.name;
			o.textContent = x.name + (x.current ? " (現在)" : "");
			sel.appendChild(o);
		});
		if (d.current && drivers.some(function(x){ return x.name === d.current; }))
			sel.value = d.current;
		else if (drivers.length)
			sel.value = drivers[0].name;
		return loadChannels(sel.value);
	});
}

function connectEvents(){
	if (es){ es.close(); es = null; }
	if (!token){ setConn(false); return; }
	es = new EventSource("/api/v1/events?token=" + encodeURIComponent(token));
	es.onopen = function(){ setConn(true); };
	es.onerror = function(){ setConn(false); };
	es.addEventListener("status", function(e){
		try { applyStatus(JSON.parse(e.data)); } catch(_){}
	});
}

function init(){
	if (!token){ showToken(); return; }
	api("/api/v1/status").then(function(s){
		applyStatus(s);
		return loadDrivers();
	}).then(function(){
		connectEvents();
	}).catch(function(e){ console.error(e); });
}

$("tokenSave").onclick = function(){
	var value = $("tokenInput").value.trim();
	if (!value) return;
	token = value;
	localStorage.setItem("tvtest_token", token);
	$("tokenOverlay").classList.add("hidden");
	init();
};
$("refresh").onclick = function(){ loadDrivers().catch(function(e){ console.error(e); }); };
$("driver").onchange = function(){ loadChannels($("driver").value).catch(function(e){ console.error(e); }); };
$("space").onchange = renderChannels;
$("volume").oninput = function(){ $("volLabel").textContent = $("volume").value; };
$("volume").onchange = function(){
	api("/api/v1/volume", {method:"PUT", body: JSON.stringify({volume: Number($("volume").value)})})
		.catch(function(e){ console.error(e); });
};
$("mute").onclick = function(){
	var mute = !(lastStatus && lastStatus.mute);
	api("/api/v1/mute", {method:"POST", body: JSON.stringify({mute: mute})})
		.catch(function(e){ console.error(e); });
};
function setScale(percent){
	api("/api/v1/window", {method:"POST", body: JSON.stringify({scale: percent})})
		.then(applyStatus)
		.catch(function(e){ alert("表示倍率を変更できませんでした。\n" + e.message); });
}
$("size25").onclick = function(){ setScale(25); };
$("size50").onclick = function(){ setScale(50); };
$("size100").onclick = function(){ setScale(100); };
$("sizeFull").onclick = function(){
	if (lastStatus && lastStatus.window && lastStatus.window.fullscreen) return;
	api("/api/v1/window", {method:"POST", body: JSON.stringify({fullscreen: true})})
		.then(applyStatus)
		.catch(function(e){ alert("全画面表示にできませんでした。\n" + e.message); });
};
$("caption").onclick = function(){
	var enabled = !(lastStatus && lastStatus.caption && lastStatus.caption.enabled);
	api("/api/v1/caption", {method:"POST", body: JSON.stringify({enabled: enabled})})
		.then(applyStatus)
		.catch(function(e){ alert("字幕を切り替えられませんでした。\n" + e.message); });
};
$("up").onclick = function(){
	api("/api/v1/channel", {method:"POST", body: JSON.stringify({direction:"up"})})
		.catch(function(e){ console.error(e); });
};
$("down").onclick = function(){
	api("/api/v1/channel", {method:"POST", body: JSON.stringify({direction:"down"})})
		.catch(function(e){ console.error(e); });
};

init();
})();
</script>
</body>
</html>
)HTML";


// HTTP サーバー
class CHttpServer
{
public:
	typedef std::function<void(ApiRequest&)> RequestHandler;

	CHttpServer() = default;
	~CHttpServer() { Stop(); }

	bool Start(const std::string &BindAddress, int Port, const std::string &Token,
			   RequestHandler Handler, std::string *pError);
	void Stop();
	bool IsRunning() const { return m_fRunning; }
	void Broadcast(const std::string &EventName, const std::string &Json);

private:
	struct SseClient
	{
		SOCKET Socket = INVALID_SOCKET;
		HANDLE Event = nullptr;
		std::deque<std::string> Queue;
		std::atomic<bool> Dead{false};
	};

	struct ClientParam
	{
		CHttpServer *pServer;
		SOCKET Socket;
	};

	SOCKET m_ListenSocket = INVALID_SOCKET;
	HANDLE m_hAcceptThread = nullptr;
	HANDLE m_hStopEvent = nullptr;
	std::atomic<bool> m_fRunning{false};
	std::string m_Token;
	RequestHandler m_Handler;

	std::mutex m_ClientMutex;
	std::vector<SseClient*> m_SseClients;

	std::mutex m_ThreadMutex;
	std::vector<HANDLE> m_Threads;

	static unsigned int __stdcall AcceptThreadProc(void *pParam);
	static unsigned int __stdcall ClientThreadProc(void *pParam);

	void AcceptLoop();
	void ReapThreads();
	void ClientThread(SOCKET Socket);
	void HandleClient(SOCKET Socket);
	bool ReadRequest(SOCKET Socket, ApiRequest &Request);
	bool SendAll(SOCKET Socket, const char *pData, size_t Length);
	void SendResponse(SOCKET Socket, const ApiRequest &Response);
	void SendSse(SOCKET Socket, const ApiRequest &Initial);
	void RemoveSseClient(SseClient *pClient);
	bool CheckAuth(const ApiRequest &Request) const;
};


bool CHttpServer::Start(const std::string &BindAddress, int Port, const std::string &Token,
						RequestHandler Handler, std::string *pError)
{
	Stop();

	if (Port < 1 || Port > 65535) {
		if (pError)
			*pError = "ポート番号が不正です";
		return false;
	}

	m_Token = Token;
	m_Handler = Handler;

	m_ListenSocket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (m_ListenSocket == INVALID_SOCKET) {
		if (pError)
			*pError = "socket() に失敗しました: " + IntToString(::WSAGetLastError());
		return false;
	}

	// 設定変更などで再起動した際に TIME_WAIT で bind が失敗しないようにする
	BOOL Reuse = TRUE;
	::setsockopt(m_ListenSocket, SOL_SOCKET, SO_REUSEADDR,
				 reinterpret_cast<const char*>(&Reuse), sizeof(Reuse));

	sockaddr_in Address = {};
	Address.sin_family = AF_INET;
	Address.sin_port = ::htons(static_cast<unsigned short>(Port));
	if (BindAddress.empty() || BindAddress == "0.0.0.0" || BindAddress == "*") {
		Address.sin_addr.s_addr = ::htonl(INADDR_ANY);
	} else {
		if (::InetPtonA(AF_INET, BindAddress.c_str(), &Address.sin_addr) != 1) {
			if (pError)
				*pError = "バインドアドレスが不正です: " + BindAddress;
			::closesocket(m_ListenSocket);
			m_ListenSocket = INVALID_SOCKET;
			return false;
		}
	}

	if (::bind(m_ListenSocket, reinterpret_cast<const sockaddr*>(&Address), sizeof(Address)) != 0) {
		if (pError)
			*pError = "bind() に失敗しました: " + IntToString(::WSAGetLastError());
		::closesocket(m_ListenSocket);
		m_ListenSocket = INVALID_SOCKET;
		return false;
	}

	if (::listen(m_ListenSocket, SOMAXCONN) != 0) {
		if (pError)
			*pError = "listen() に失敗しました: " + IntToString(::WSAGetLastError());
		::closesocket(m_ListenSocket);
		m_ListenSocket = INVALID_SOCKET;
		return false;
	}

	m_hStopEvent = ::CreateEvent(nullptr, TRUE, FALSE, nullptr);
	if (m_hStopEvent == nullptr) {
		if (pError)
			*pError = "CreateEvent() に失敗しました";
		::closesocket(m_ListenSocket);
		m_ListenSocket = INVALID_SOCKET;
		return false;
	}

	m_fRunning = true;
	m_hAcceptThread = reinterpret_cast<HANDLE>(
		::_beginthreadex(nullptr, 0, AcceptThreadProc, this, 0, nullptr));
	if (m_hAcceptThread == nullptr) {
		if (pError)
			*pError = "受信用スレッドを作成できませんでした";
		m_fRunning = false;
		::CloseHandle(m_hStopEvent);
		m_hStopEvent = nullptr;
		::closesocket(m_ListenSocket);
		m_ListenSocket = INVALID_SOCKET;
		return false;
	}

	return true;
}


void CHttpServer::Stop()
{
	if (!m_fRunning && m_ListenSocket == INVALID_SOCKET && m_hAcceptThread == nullptr)
		return;

	m_fRunning = false;
	if (m_hStopEvent)
		::SetEvent(m_hStopEvent);

	if (m_hAcceptThread) {
		::WaitForSingleObject(m_hAcceptThread, 5000);
		::CloseHandle(m_hAcceptThread);
		m_hAcceptThread = nullptr;
	}

	if (m_ListenSocket != INVALID_SOCKET) {
		::closesocket(m_ListenSocket);
		m_ListenSocket = INVALID_SOCKET;
	}

	{
		std::lock_guard<std::mutex> Lock(m_ClientMutex);
		for (SseClient *pClient : m_SseClients)
			::shutdown(pClient->Socket, SD_BOTH);
	}

	std::vector<HANDLE> Threads;
	{
		std::lock_guard<std::mutex> Lock(m_ThreadMutex);
		Threads.swap(m_Threads);
	}
	for (HANDLE hThread : Threads) {
		::WaitForSingleObject(hThread, 15000);
		::CloseHandle(hThread);
	}

	{
		std::lock_guard<std::mutex> Lock(m_ClientMutex);
		for (SseClient *pClient : m_SseClients) {
			if (pClient->Event)
				::CloseHandle(pClient->Event);
			::closesocket(pClient->Socket);
			delete pClient;
		}
		m_SseClients.clear();
	}

	if (m_hStopEvent) {
		::CloseHandle(m_hStopEvent);
		m_hStopEvent = nullptr;
	}
	m_Handler = nullptr;
}


unsigned int __stdcall CHttpServer::AcceptThreadProc(void *pParam)
{
	static_cast<CHttpServer*>(pParam)->AcceptLoop();
	return 0;
}


void CHttpServer::AcceptLoop()
{
	::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

	while (m_fRunning) {
		ReapThreads();

		fd_set ReadSet;
		FD_ZERO(&ReadSet);
		FD_SET(m_ListenSocket, &ReadSet);
		timeval Timeout = {0, 200000};
		const int Result = ::select(0, &ReadSet, nullptr, nullptr, &Timeout);
		if (!m_fRunning)
			break;
		if (Result <= 0)
			continue;

		sockaddr_in Address = {};
		int AddressLength = sizeof(Address);
		const SOCKET Socket = ::accept(
			m_ListenSocket, reinterpret_cast<sockaddr*>(&Address), &AddressLength);
		if (Socket == INVALID_SOCKET)
			continue;

		ClientParam *pParam = new ClientParam;
		pParam->pServer = this;
		pParam->Socket = Socket;
		const uintptr_t Thread = ::_beginthreadex(
			nullptr, 0, ClientThreadProc, pParam, 0, nullptr);
		if (Thread == 0) {
			delete pParam;
			::closesocket(Socket);
			continue;
		}
		{
			std::lock_guard<std::mutex> Lock(m_ThreadMutex);
			m_Threads.push_back(reinterpret_cast<HANDLE>(Thread));
		}
	}
}


void CHttpServer::ReapThreads()
{
	std::lock_guard<std::mutex> Lock(m_ThreadMutex);
	auto It = m_Threads.begin();
	while (It != m_Threads.end()) {
		if (::WaitForSingleObject(*It, 0) == WAIT_OBJECT_0) {
			::CloseHandle(*It);
			It = m_Threads.erase(It);
		} else {
			++It;
		}
	}
}


unsigned int __stdcall CHttpServer::ClientThreadProc(void *pParam)
{
	ClientParam *pClientParam = static_cast<ClientParam*>(pParam);
	CHttpServer *pThis = pClientParam->pServer;
	const SOCKET Socket = pClientParam->Socket;
	delete pClientParam;

	::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

	DWORD Timeout = 10000;
	::setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO,
				 reinterpret_cast<const char*>(&Timeout), sizeof(Timeout));
	::setsockopt(Socket, SOL_SOCKET, SO_SNDTIMEO,
				 reinterpret_cast<const char*>(&Timeout), sizeof(Timeout));
	BOOL NoDelay = TRUE;
	::setsockopt(Socket, IPPROTO_TCP, TCP_NODELAY,
				 reinterpret_cast<const char*>(&NoDelay), sizeof(NoDelay));

	pThis->ClientThread(Socket);
	::closesocket(Socket);
	return 0;
}


void CHttpServer::ClientThread(SOCKET Socket)
{
	try {
		HandleClient(Socket);
	} catch (...) {
	}
}


void CHttpServer::HandleClient(SOCKET Socket)
{
	ApiRequest Request;
	if (!ReadRequest(Socket, Request)) {
		SetError(Request, 400, "リクエストが不正です");
		SendResponse(Socket, Request);
		return;
	}

	const bool IsPublic = Request.Path == "/"
		|| Request.Path == "/index.html"
		|| Request.Path == "/favicon.ico";

	if (!IsPublic && !CheckAuth(Request)) {
		SetError(Request, 401, "認証が必要です");
		SendResponse(Socket, Request);
		return;
	}

	if (Request.Path == "/" || Request.Path == "/index.html") {
		Request.Status = 200;
		Request.ContentType = "text/html; charset=utf-8";
		Request.ResponseBody = INDEX_HTML;
		SendResponse(Socket, Request);
		return;
	}

	if (Request.Path == "/favicon.ico") {
		Request.Status = 204;
		Request.ContentType = "text/plain";
		Request.ResponseBody.clear();
		SendResponse(Socket, Request);
		return;
	}

	if (Request.Path == "/api/v1/events") {
		if (Request.Method != "GET") {
			SetError(Request, 405, "このメソッドは使用できません");
			SendResponse(Socket, Request);
			return;
		}
		bool fTooMany = false;
		{
			std::lock_guard<std::mutex> Lock(m_ClientMutex);
			fTooMany = m_SseClients.size() >= MAX_SSE_CLIENTS;
		}
		if (fTooMany) {
			SetError(Request, 503, "SSE の接続数が上限に達しています");
			SendResponse(Socket, Request);
			return;
		}
		// 接続直後に現在の状態を 1 回送る
		ApiRequest Status;
		Status.Method = "GET";
		Status.Path = "/api/v1/status";
		if (m_Handler)
			m_Handler(Status);
		else
			SetError(Status, 503, "サーバーの準備ができていません");
		SendSse(Socket, Status);
		return;
	}

	if (!m_Handler) {
		SetError(Request, 503, "サーバーの準備ができていません");
		SendResponse(Socket, Request);
		return;
	}

	m_Handler(Request);
	SendResponse(Socket, Request);
}


bool CHttpServer::ReadRequest(SOCKET Socket, ApiRequest &Request)
{
	std::string Buffer;
	char Temp[4096];

	for (;;) {
		const size_t HeaderEnd = Buffer.find("\r\n\r\n");
		if (HeaderEnd != std::string::npos)
			break;
		if (Buffer.size() > MAX_HEADER_SIZE)
			return false;
		const int Length = ::recv(Socket, Temp, sizeof(Temp), 0);
		if (Length <= 0)
			return false;
		Buffer.append(Temp, static_cast<size_t>(Length));
	}

	const size_t HeaderEnd = Buffer.find("\r\n\r\n");
	const std::string HeaderText = Buffer.substr(0, HeaderEnd);
	std::string Rest = Buffer.substr(HeaderEnd + 4);

	// リクエストライン
	const size_t LineEnd = HeaderText.find("\r\n");
	const std::string RequestLine =
		LineEnd == std::string::npos ? HeaderText : HeaderText.substr(0, LineEnd);
	const size_t Space1 = RequestLine.find(' ');
	if (Space1 == std::string::npos)
		return false;
	const size_t Space2 = RequestLine.find(' ', Space1 + 1);
	if (Space2 == std::string::npos)
		return false;
	Request.Method = RequestLine.substr(0, Space1);
	std::string Target = RequestLine.substr(Space1 + 1, Space2 - Space1 - 1);

	// 絶対 URI 形式への対応
	if (Target.compare(0, 7, "http://") == 0 || Target.compare(0, 8, "https://") == 0) {
		const size_t Slash = Target.find('/', Target.find("://") + 3);
		Target = Slash == std::string::npos ? "/" : Target.substr(Slash);
	}

	const size_t QueryPos = Target.find('?');
	if (QueryPos == std::string::npos) {
		Request.Path = Target;
	} else {
		Request.Path = Target.substr(0, QueryPos);
		ParseQuery(Target.substr(QueryPos + 1), Request.Query);
	}
	if (Request.Path.empty())
		Request.Path = "/";

	// ヘッダ
	size_t Pos = LineEnd == std::string::npos ? HeaderText.size() : LineEnd + 2;
	while (Pos < HeaderText.size()) {
		const size_t End = HeaderText.find("\r\n", Pos);
		const std::string Line = HeaderText.substr(
			Pos, End == std::string::npos ? std::string::npos : End - Pos);
		const size_t Colon = Line.find(':');
		if (Colon != std::string::npos) {
			Request.Headers[ToLower(Trim(Line.substr(0, Colon)))] =
				Trim(Line.substr(Colon + 1));
		}
		if (End == std::string::npos)
			break;
		Pos = End + 2;
	}

	// ボディ
	size_t ContentLength = 0;
	auto It = Request.Headers.find("content-length");
	if (It != Request.Headers.end()) {
		int Value = 0;
		if (ParseInt(It->second, &Value) && Value > 0)
			ContentLength = static_cast<size_t>(Value);
	}
	if (ContentLength > MAX_BODY_SIZE)
		return false;

	while (Rest.size() < ContentLength) {
		const int Length = ::recv(Socket, Temp, sizeof(Temp), 0);
		if (Length <= 0)
			return false;
		Rest.append(Temp, static_cast<size_t>(Length));
	}
	Request.Body = Rest.substr(0, ContentLength);

	return true;
}


bool CHttpServer::SendAll(SOCKET Socket, const char *pData, size_t Length)
{
	while (Length > 0) {
		const size_t Chunk = std::min<size_t>(Length, 65536);
		const int Sent = ::send(Socket, pData, static_cast<int>(Chunk), 0);
		if (Sent <= 0)
			return false;
		pData += Sent;
		Length -= static_cast<size_t>(Sent);
	}
	return true;
}


namespace {

const char *StatusCodeText(int Status)
{
	switch (Status) {
	case 200: return "OK";
	case 204: return "No Content";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 409: return "Conflict";
	case 413: return "Payload Too Large";
	case 500: return "Internal Server Error";
	case 503: return "Service Unavailable";
	default:  return "OK";
	}
}

} // namespace


void CHttpServer::SendResponse(SOCKET Socket, const ApiRequest &Response)
{
	std::string Header;
	Header += "HTTP/1.1 " + IntToString(Response.Status) + " "
		+ StatusCodeText(Response.Status) + "\r\n";
	Header += "Content-Type: " + Response.ContentType + "\r\n";
	Header += "Content-Length: " + IntToString(
		static_cast<long long>(Response.ResponseBody.size())) + "\r\n";
	Header += "Cache-Control: no-store\r\n";
	Header += "X-Content-Type-Options: nosniff\r\n";
	Header += "Connection: close\r\n";
	if (!Response.ExtraHeaders.empty())
		Header += Response.ExtraHeaders;
	Header += "\r\n";

	SendAll(Socket, Header.data(), Header.size());
	if (!Response.ResponseBody.empty())
		SendAll(Socket, Response.ResponseBody.data(), Response.ResponseBody.size());
}


void CHttpServer::SendSse(SOCKET Socket, const ApiRequest &Initial)
{
	std::string Header;
	Header += "HTTP/1.1 200 OK\r\n";
	Header += "Content-Type: text/event-stream; charset=utf-8\r\n";
	Header += "Cache-Control: no-cache, no-transform\r\n";
	Header += "X-Accel-Buffering: no\r\n";
	Header += "X-Content-Type-Options: nosniff\r\n";
	Header += "Connection: keep-alive\r\n";
	Header += "\r\n";
	if (!SendAll(Socket, Header.data(), Header.size()))
		return;
	static const char RetryDirective[] = "retry: 3000\n\n";
	if (!SendAll(Socket, RetryDirective, sizeof(RetryDirective) - 1))
		return;

	std::string InitialMessage = "event: status\ndata: ";
	InitialMessage += Initial.ResponseBody.empty() ? "{}" : Initial.ResponseBody;
	InitialMessage += "\n\n";
	if (!SendAll(Socket, InitialMessage.data(), InitialMessage.size()))
		return;

	SseClient *pClient = new SseClient;
	pClient->Socket = Socket;
	pClient->Event = ::CreateEvent(nullptr, FALSE, FALSE, nullptr);
	if (pClient->Event == nullptr) {
		delete pClient;
		return;
	}

	{
		std::lock_guard<std::mutex> Lock(m_ClientMutex);
		if (!m_fRunning) {
			::CloseHandle(pClient->Event);
			delete pClient;
			return;
		}
		m_SseClients.push_back(pClient);
	}

	for (;;) {
		HANDLE Handles[2] = {pClient->Event, m_hStopEvent};
		const DWORD Result = ::WaitForMultipleObjects(2, Handles, FALSE, 15000);
		if (Result == WAIT_OBJECT_0 + 1)
			break;

		if (Result == WAIT_OBJECT_0) {
			std::deque<std::string> Messages;
			{
				std::lock_guard<std::mutex> Lock(m_ClientMutex);
				Messages.swap(pClient->Queue);
			}
			bool fOK = true;
			for (const std::string &Message : Messages) {
				if (!SendAll(Socket, Message.data(), Message.size())) {
					fOK = false;
					break;
				}
			}
			if (!fOK)
				break;
		} else if (Result == WAIT_TIMEOUT) {
			if (!SendAll(Socket, ": ping\n\n", 8))
				break;
		} else {
			break;
		}

		// 切断を検出する
		fd_set ReadSet;
		FD_ZERO(&ReadSet);
		FD_SET(Socket, &ReadSet);
		timeval Timeout = {0, 0};
		if (::select(0, &ReadSet, nullptr, nullptr, &Timeout) > 0) {
			char Buffer;
			const int Length = ::recv(Socket, &Buffer, 1, MSG_PEEK);
			if (Length <= 0)
				break;
		}

		if (!m_fRunning || pClient->Dead)
			break;
	}

	RemoveSseClient(pClient);
}


void CHttpServer::RemoveSseClient(SseClient *pClient)
{
	{
		std::lock_guard<std::mutex> Lock(m_ClientMutex);
		auto It = std::find(m_SseClients.begin(), m_SseClients.end(), pClient);
		if (It != m_SseClients.end())
			m_SseClients.erase(It);
	}
	if (pClient->Event)
		::CloseHandle(pClient->Event);
	delete pClient;
}


bool CHttpServer::CheckAuth(const ApiRequest &Request) const
{
	if (m_Token.empty())
		return false;

	std::string Token;

	auto It = Request.Headers.find("authorization");
	if (It != Request.Headers.end() && StartsWithNoCase(It->second, "Bearer "))
		Token = Trim(It->second.substr(7));

	if (Token.empty()) {
		It = Request.Headers.find("x-api-token");
		if (It != Request.Headers.end())
			Token = It->second;
	}

	if (Token.empty()) {
		It = Request.Query.find("token");
		if (It != Request.Query.end())
			Token = It->second;
	}

	return SecureEqual(Token, m_Token);
}


void CHttpServer::Broadcast(const std::string &EventName, const std::string &Json)
{
	const std::string Message =
		"event: " + EventName + "\ndata: " + Json + "\n\n";

	std::lock_guard<std::mutex> Lock(m_ClientMutex);
	for (SseClient *pClient : m_SseClients) {
		if (pClient->Dead)
			continue;
		if (pClient->Queue.size() >= 64) {
			pClient->Dead = true;
			::shutdown(pClient->Socket, SD_BOTH);
			continue;
		}
		pClient->Queue.push_back(Message);
		::SetEvent(pClient->Event);
	}
}

} // namespace


// API リクエストを UI スレッドで処理するためのジョブ
struct ApiJob
{
	ApiRequest Request;
	HANDLE DoneEvent = nullptr;
	std::atomic<bool> Canceled{false};

	~ApiJob()
	{
		if (DoneEvent)
			::CloseHandle(DoneEvent);
	}
};


class CWebApiPlugin : public TVTest::CTVTestPlugin
{
public:
	bool GetPluginInfo(TVTest::PluginInfo *pInfo) override;
	bool Initialize() override;
	bool Finalize() override;

private:
	static const LPCTSTR WINDOW_CLASS_NAME;

	TCHAR m_szIniFileName[MAX_PATH] = {};
	HWND m_hwndMsg = nullptr;
	bool m_fWsaStarted = false;
	bool m_fEnabled = false;
	bool m_fRestoreEnable = false;

	std::wstring m_BindAddress;
	int m_Port = DEFAULT_PORT;
	std::wstring m_Token;
	std::wstring m_CaptionPlugin;
	std::wstring m_CaptionWindowClass;

	CHttpServer m_Server;
	std::atomic<bool> m_fStopping{false};
	std::atomic<bool> m_fNotifyPending{false};

	std::mutex m_JobMutex;
	std::vector<std::shared_ptr<ApiJob>> m_Jobs;

	void LoadSettings();
	void SaveSettings();
	bool CreateMessageWindow();
	void DestroyMessageWindow();

	void OnEnable(bool fEnable);
	void OnSettings(HWND hwndOwner);
	void StartServer();
	void StopServer();
	void RestartServer();
	bool ShowSettingsDialog(HWND hwndOwner);

	void QueueApiRequest(ApiRequest &Request);
	void ProcessJobQueue();
	void HandleApiRequest(ApiRequest &Request);

	std::string BuildStatusJson();
	std::string BuildDriversJson();
	bool BuildChannelsJson(const std::string &Driver, std::string *pJson, std::string *pError);
	std::string BuildVolumeJson();
	std::string BuildWindowJson();
	std::string BuildCaptionJson();

	bool IsCaptionPluginEnabled() const;
	bool SetWindowScale(int Percent);
	bool SetMaximized(bool fMaximize);
	bool SetFullscreen(bool fFullscreen);
	bool SetCaptionEnabled(bool fEnable);

	void BroadcastStatus();

	static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
	static LRESULT CALLBACK EventCallback(
		UINT Event, LPARAM lParam1, LPARAM lParam2, void *pClientData);
	static INT_PTR CALLBACK SettingsDlgProc(
		HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam, void *pClientData);
};


const LPCTSTR CWebApiPlugin::WINDOW_CLASS_NAME = TEXT("TVTest WebAPI Window");


bool CWebApiPlugin::GetPluginInfo(TVTest::PluginInfo *pInfo)
{
	pInfo->Type = TVTest::PLUGIN_TYPE_NORMAL;
	pInfo->Flags = TVTest::PLUGIN_FLAG_HASSETTINGS;
	pInfo->pszPluginName = L"Web API";
	pInfo->pszCopyright = L"Copyright (c) 2026 klm923 / MIT License";
	pInfo->pszDescription = L"LAN 内のブラウザからチャンネルと音量を操作します。 (v1.1.0)";
	return true;
}


bool CWebApiPlugin::Initialize()
{
	::GetModuleFileName(g_hinstDLL, m_szIniFileName, _countof(m_szIniFileName));
	::PathRenameExtension(m_szIniFileName, TEXT(".ini"));
	LoadSettings();

	if (!CreateMessageWindow())
		return false;

	WSADATA WsaData;
	if (::WSAStartup(MAKEWORD(2, 2), &WsaData) != 0) {
		DestroyMessageWindow();
		return false;
	}
	m_fWsaStarted = true;

	if (!m_pApp->SetEventCallback(EventCallback, this)) {
		::WSACleanup();
		m_fWsaStarted = false;
		DestroyMessageWindow();
		return false;
	}

	// TVTest 側のプラグイン一覧に保存されていない場合でも、
	// WebAPI.ini の Enabled 設定から有効状態を復元する。
	if (m_pApp->IsPluginEnabled()) {
		OnEnable(true);
	} else if (m_fRestoreEnable) {
		if (!m_pApp->EnablePlugin(true))
			m_pApp->AddLog(
				L"Web API プラグインを有効に戻せませんでした。",
				TVTest::LOG_TYPE_ERROR);
	}

	return true;
}


bool CWebApiPlugin::Finalize()
{
	StopServer();
	DestroyMessageWindow();

	if (m_fWsaStarted) {
		::WSACleanup();
		m_fWsaStarted = false;
	}

	return true;
}


void CWebApiPlugin::LoadSettings()
{
	WCHAR Buffer[1024];

	::GetPrivateProfileString(
		TEXT("Settings"), TEXT("BindAddress"), TEXT("127.0.0.1"),
		Buffer, _countof(Buffer), m_szIniFileName);
	m_BindAddress = Buffer;

	m_Port = static_cast<int>(::GetPrivateProfileInt(
		TEXT("Settings"), TEXT("Port"), DEFAULT_PORT, m_szIniFileName));
	if (m_Port < 1 || m_Port > 65535)
		m_Port = DEFAULT_PORT;

	::GetPrivateProfileString(
		TEXT("Settings"), TEXT("Token"), TEXT(""),
		Buffer, _countof(Buffer), m_szIniFileName);
	m_Token = Buffer;

	// 字幕表示に使用するプラグイン。
	// ここで指定した .tvtp の有効/無効を切り替えることで字幕をオン/オフする。
	::GetPrivateProfileString(
		TEXT("Settings"), TEXT("CaptionPlugin"), TEXT("TVCaptionMod2.tvtp"),
		Buffer, _countof(Buffer), m_szIniFileName);
	m_CaptionPlugin = Buffer;

	// TVCaptionMod2 が有効なときに作成するメッセージ専用ウィンドウのクラス名。
	// 通常は変更する必要はない。
	::GetPrivateProfileString(
		TEXT("Settings"), TEXT("CaptionWindowClass"), TEXT("TVTest TVCaption2"),
		Buffer, _countof(Buffer), m_szIniFileName);
	m_CaptionWindowClass = Buffer;

	// 前回終了時に有効だったかどうか。
	// TVTest 側のプラグイン一覧とは別に保存し、次回起動時に復元する。
	m_fRestoreEnable = ::GetPrivateProfileInt(
		TEXT("Settings"), TEXT("Enabled"), 0, m_szIniFileName) != 0;

	if (m_Token.empty()) {
		m_Token = GenerateToken();
		SaveSettings();
	}
}


void CWebApiPlugin::SaveSettings()
{
	::WritePrivateProfileString(
		TEXT("Settings"), TEXT("BindAddress"), m_BindAddress.c_str(), m_szIniFileName);

	TCHAR PortText[16];
	::wsprintf(PortText, TEXT("%d"), m_Port);
	::WritePrivateProfileString(
		TEXT("Settings"), TEXT("Port"), PortText, m_szIniFileName);

	::WritePrivateProfileString(
		TEXT("Settings"), TEXT("Token"), m_Token.c_str(), m_szIniFileName);
}


bool CWebApiPlugin::CreateMessageWindow()
{
	WNDCLASS wc = {};
	wc.lpfnWndProc = WndProc;
	wc.hInstance = g_hinstDLL;
	wc.lpszClassName = WINDOW_CLASS_NAME;
	if (::RegisterClass(&wc) == 0) {
		if (::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
			return false;
	}

	m_hwndMsg = ::CreateWindowEx(
		0, WINDOW_CLASS_NAME, nullptr, WS_POPUP,
		0, 0, 0, 0, HWND_MESSAGE, nullptr, g_hinstDLL, this);
	return m_hwndMsg != nullptr;
}


void CWebApiPlugin::DestroyMessageWindow()
{
	if (m_hwndMsg) {
		::DestroyWindow(m_hwndMsg);
		m_hwndMsg = nullptr;
	}
	::UnregisterClass(WINDOW_CLASS_NAME, g_hinstDLL);
}


void CWebApiPlugin::OnEnable(bool fEnable)
{
	// 次回起動時に有効状態を復元できるよう WebAPI.ini に保存する。
	::WritePrivateProfileString(
		TEXT("Settings"), TEXT("Enabled"), fEnable ? TEXT("1") : TEXT("0"),
		m_szIniFileName);

	if (m_fEnabled == fEnable && m_Server.IsRunning() == fEnable)
		return;
	m_fEnabled = fEnable;

	if (fEnable)
		StartServer();
	else
		StopServer();
}


void CWebApiPlugin::OnSettings(HWND hwndOwner)
{
	if (ShowSettingsDialog(hwndOwner)) {
		SaveSettings();
		if (m_fEnabled)
			RestartServer();
	}
}


void CWebApiPlugin::StartServer()
{
	if (m_Server.IsRunning())
		return;
	if (m_hwndMsg == nullptr)
		return;

	m_fStopping = false;
	m_fNotifyPending = false;

	const std::string BindAddress = Utf8Encode(m_BindAddress);
	const std::string Token = Utf8Encode(m_Token);

	std::string Error;
	const bool fStarted = m_Server.Start(
		BindAddress, m_Port, Token,
		[this](ApiRequest &Request) { QueueApiRequest(Request); },
		&Error);

	if (fStarted) {
		WCHAR LogText[256];
		::wsprintf(LogText, TEXT("Web API サーバーを開始しました。(ポート %d)"), m_Port);
		m_pApp->AddLog(LogText);
		m_pApp->AddLog(L"ブラウザから http://<この PC の IP>:<ポート>/ にアクセスしてください。");
	} else {
		const std::wstring ErrorText = Utf8Decode(Error);
		m_pApp->AddLog(
			(L"Web API サーバーを開始できませんでした。(ポート " + std::to_wstring(m_Port)
				+ L" : " + ErrorText + L")").c_str(),
			TVTest::LOG_TYPE_ERROR);
	}
}


void CWebApiPlugin::StopServer()
{
	if (!m_Server.IsRunning()) {
		m_fStopping = false;
		return;
	}

	m_fStopping = true;

	// 処理待ちのジョブをキャンセルして待機中のスレッドを解放する
	{
		std::lock_guard<std::mutex> Lock(m_JobMutex);
		for (auto &Job : m_Jobs) {
			Job->Canceled = true;
			SetError(Job->Request, 503, "サーバーを停止しています");
			::SetEvent(Job->DoneEvent);
		}
		m_Jobs.clear();
	}

	m_Server.Stop();

	m_fStopping = false;

	if (m_fEnabled)
		m_pApp->AddLog(L"Web API サーバーを停止しました。");
}


void CWebApiPlugin::RestartServer()
{
	StopServer();
	StartServer();
}


void CWebApiPlugin::QueueApiRequest(ApiRequest &Request)
{
	if (m_fStopping || m_hwndMsg == nullptr) {
		SetError(Request, 503, "サーバーの準備ができていません");
		return;
	}

	std::shared_ptr<ApiJob> Job;
	try {
		Job = std::make_shared<ApiJob>();
	} catch (...) {
		SetError(Request, 503, "メモリが不足しています");
		return;
	}

	Job->Request = Request;
	Job->DoneEvent = ::CreateEvent(nullptr, TRUE, FALSE, nullptr);
	if (Job->DoneEvent == nullptr) {
		SetError(Request, 503, "メモリが不足しています");
		return;
	}

	{
		std::lock_guard<std::mutex> Lock(m_JobMutex);
		if (m_fStopping) {
			SetError(Request, 503, "サーバーを停止しています");
			return;
		}
		m_Jobs.push_back(Job);
	}

	if (!::PostMessage(m_hwndMsg, WM_WEBAPI_REQUEST, 0, 0)) {
		{
			std::lock_guard<std::mutex> Lock(m_JobMutex);
			auto It = std::find(m_Jobs.begin(), m_Jobs.end(), Job);
			if (It != m_Jobs.end())
				m_Jobs.erase(It);
		}
		SetError(Request, 503, "メッセージを送信できませんでした");
		return;
	}

	const DWORD Result = ::WaitForSingleObject(Job->DoneEvent, REQUEST_TIMEOUT_MS);
	if (Result == WAIT_OBJECT_0) {
		Request = Job->Request;
	} else {
		Job->Canceled = true;
		SetError(Request, 503, "TVTest が応答していません");
	}
}


void CWebApiPlugin::ProcessJobQueue()
{
	std::vector<std::shared_ptr<ApiJob>> Jobs;
	{
		std::lock_guard<std::mutex> Lock(m_JobMutex);
		Jobs.swap(m_Jobs);
	}

	for (auto &Job : Jobs) {
		if (!Job->Canceled && !m_fStopping)
			HandleApiRequest(Job->Request);
		else
			SetError(Job->Request, 503, "サーバーを停止しています");
		::SetEvent(Job->DoneEvent);
	}
}


void CWebApiPlugin::HandleApiRequest(ApiRequest &Request)
{
	Request.Status = 200;
	Request.ContentType = "application/json; charset=utf-8";
	Request.ResponseBody.clear();

	if (!Request.Body.empty()) {
		if (!ParseJsonObject(Request.Body, Request.Params))
			ParseQuery(Request.Body, Request.Params);
	}

	if (Request.Path == "/api/v1/status" && Request.Method == "GET") {
		Request.ResponseBody = BuildStatusJson();
		return;
	}

	if (Request.Path == "/api/v1/drivers" && Request.Method == "GET") {
		Request.ResponseBody = BuildDriversJson();
		return;
	}

	if (Request.Path == "/api/v1/channels" && Request.Method == "GET") {
		std::string Error;
		if (!BuildChannelsJson(GetParam(Request, "driver"), &Request.ResponseBody, &Error))
			SetError(Request, 500, Error);
		return;
	}

	if (Request.Path == "/api/v1/volume" && Request.Method == "GET") {
		Request.ResponseBody = BuildVolumeJson();
		return;
	}

	if (Request.Path == "/api/v1/volume"
			&& (Request.Method == "PUT" || Request.Method == "POST")) {
		int Volume = 0;
		if (!ParseInt(GetParam(Request, "volume"), &Volume)
				&& !ParseInt(GetParam(Request, "value"), &Volume)) {
			SetError(Request, 400, "volume を指定してください");
			return;
		}
		Volume = std::max(0, std::min(100, Volume));
		if (!m_pApp->SetVolume(Volume)) {
			SetError(Request, 500, "音量を設定できませんでした");
			return;
		}
		Request.ResponseBody = BuildVolumeJson();
		return;
	}

	if (Request.Path == "/api/v1/mute" && Request.Method == "POST") {
		bool Mute = false;
		if (!ParseBool(GetParam(Request, "mute"), &Mute)) {
			SetError(Request, 400, "mute を指定してください");
			return;
		}
		if (!m_pApp->SetMute(Mute)) {
			SetError(Request, 500, "消音状態を設定できませんでした");
			return;
		}
		Request.ResponseBody = BuildVolumeJson();
		return;
	}

	if (Request.Path == "/api/v1/window" && Request.Method == "GET") {
		Request.ResponseBody = BuildWindowJson();
		return;
	}

	if (Request.Path == "/api/v1/window"
			&& (Request.Method == "PUT" || Request.Method == "POST")) {
		const std::string ScaleText = GetParam(Request, "scale");
		const std::string MaximizedText = GetParam(Request, "maximized");
		const std::string FullscreenText = GetParam(Request, "fullscreen");
		const bool HasScale = !ScaleText.empty();
		const bool HasMaximized = !MaximizedText.empty();
		const bool HasFullscreen = !FullscreenText.empty();
		int Scale = 0;
		bool Maximized = false;
		bool Fullscreen = false;

		if (HasScale) {
			// TVTest の [倍率] と同じ 25 / 50 / 100 (%)
			if (!ParseInt(ScaleText, &Scale)
					|| (Scale != 25 && Scale != 50 && Scale != 100)) {
				SetError(Request, 400, "scale は 25 / 50 / 100 のいずれかを指定してください");
				return;
			}
		}
		if (HasMaximized && !ParseBool(MaximizedText, &Maximized)) {
			SetError(Request, 400, "maximized が不正です");
			return;
		}
		if (HasFullscreen && !ParseBool(FullscreenText, &Fullscreen)) {
			SetError(Request, 400, "fullscreen が不正です");
			return;
		}

		if (HasScale && !SetWindowScale(Scale)) {
			SetError(Request, 500, "表示倍率を変更できませんでした");
			return;
		}

		if (!HasScale && !HasMaximized && !HasFullscreen) {
			// パラメータがない場合は全画面表示をトグルする
			const HWND hwnd = m_pApp->GetAppWindow();
			if (hwnd == nullptr) {
				SetError(Request, 500, "メインウィンドウを取得できませんでした");
				return;
			}
			if (!SetMaximized(!::IsZoomed(hwnd) && !m_pApp->GetFullscreen())) {
				SetError(Request, 500, "最大化状態を変更できませんでした");
				return;
			}
		} else {
			if (HasMaximized && !SetMaximized(Maximized)) {
				SetError(Request, 500, "最大化状態を変更できませんでした");
				return;
			}
			if (HasFullscreen && !SetFullscreen(Fullscreen)) {
				SetError(Request, 500, "全画面表示を変更できませんでした");
				return;
			}
		}

		Request.ResponseBody = BuildStatusJson();
		BroadcastStatus();
		return;
	}

	if (Request.Path == "/api/v1/caption" && Request.Method == "GET") {
		Request.ResponseBody = BuildCaptionJson();
		return;
	}

	if (Request.Path == "/api/v1/caption"
			&& (Request.Method == "PUT" || Request.Method == "POST")) {
		const std::string EnabledText = GetParam(Request, "enabled");
		bool Enabled = false;

		if (!EnabledText.empty()) {
			if (!ParseBool(EnabledText, &Enabled)) {
				SetError(Request, 400, "enabled が不正です");
				return;
			}
		} else {
			// パラメータがない場合は字幕表示をトグルする
			Enabled = !IsCaptionPluginEnabled();
		}

		if (!SetCaptionEnabled(Enabled)) {
			SetError(
				Request, 500,
				"字幕を切り替えられませんでした (TVCaptionMod2 が見つからない可能性があります)");
			return;
		}

		Request.ResponseBody = BuildStatusJson();
		BroadcastStatus();
		return;
	}

	if (Request.Path == "/api/v1/channel" && Request.Method == "POST") {
		const std::string Direction = ToLower(GetParam(Request, "direction"));
		if (!Direction.empty()) {
			const bool fNext = Direction == "up" || Direction == "next";
			const bool fPrevious = Direction == "down" || Direction == "prev"
				|| Direction == "previous";
			if (!fNext && !fPrevious) {
				SetError(Request, 400, "direction が不正です");
				return;
			}
			if (!m_pApp->SetNextChannel(fNext)) {
				SetError(Request, 409, "チャンネルを変更できませんでした");
				return;
			}
		} else {
			int Space = -1;
			int Channel = -1;
			if (!ParseInt(GetParam(Request, "space"), &Space)
					|| !ParseInt(GetParam(Request, "channel"), &Channel)) {
				SetError(Request, 400, "space と channel を指定してください");
				return;
			}

			int ServiceID = 0;
			ParseInt(GetParam(Request, "serviceId"), &ServiceID);

			bool Strict = false;
			ParseBool(GetParam(Request, "strict"), &Strict);

			const std::wstring Driver = Utf8Decode(GetParam(Request, "driver"));

			TVTest::ChannelSelectInfo Info = {};
			Info.Size = sizeof(Info);
			Info.Flags = Strict
				? TVTest::CHANNEL_SELECT_FLAG_STRICTSERVICE
				: TVTest::CHANNEL_SELECT_FLAG_NONE;
			Info.pszTuner = Driver.empty() ? nullptr : Driver.c_str();
			Info.Space = Space;
			Info.Channel = Channel;
			Info.ServiceID = static_cast<WORD>(ServiceID);

			if (!m_pApp->SelectChannel(&Info)) {
				SetError(Request, 409, "チャンネルを選択できませんでした");
				return;
			}
		}
		Request.ResponseBody = BuildStatusJson();
		return;
	}

	if (Request.Path == "/api/v1/channel" && Request.Method == "GET") {
		Request.ResponseBody = BuildStatusJson();
		return;
	}

	SetError(Request, 404, "見つかりません");
}


std::string CWebApiPlugin::BuildStatusJson()
{
	std::string Json = "{";

	WCHAR DriverName[512] = {};
	const int DriverNameLength = m_pApp->GetDriverName(DriverName, _countof(DriverName));
	const std::wstring Driver(DriverName, DriverNameLength > 0 ? DriverNameLength : 0);
	Json += "\"driver\":";
	AppendJsonString(Json, Driver);
	Json += ",\"driverConnected\":";
	Json += Driver.empty() ? "false" : "true";

	int NumSpaces = 0;
	const int CurrentSpace = m_pApp->GetTuningSpace(&NumSpaces);
	Json += ",\"space\":";
	Json += IntToString(CurrentSpace);
	Json += ",\"numSpaces\":";
	Json += IntToString(NumSpaces);
	Json += ",\"spaces\":[";

	for (int i = 0; i < NumSpaces; i++) {
		TVTest::TuningSpaceInfo Info = {};
		Info.Size = sizeof(Info);
		if (!m_pApp->GetTuningSpaceInfo(i, &Info))
			continue;
		if (Json.back() != '[')
			Json += ',';
		Json += "{\"index\":";
		Json += IntToString(i);
		Json += ",\"name\":";
		AppendJsonString(Json, Info.szName);
		Json += ",\"type\":";
		AppendJsonString(Json, std::string(SpaceTypeName(Info.Space)));
		Json += '}';
	}
	Json += "],";

	TVTest::ChannelInfo ChannelInfo = {};
	ChannelInfo.Size = sizeof(ChannelInfo);
	if (m_pApp->GetCurrentChannelInfo(&ChannelInfo)) {
		Json += "\"channel\":{\"space\":";
		Json += IntToString(ChannelInfo.Space);
		Json += ",\"index\":";
		Json += IntToString(ChannelInfo.Channel);
		Json += ",\"name\":";
		AppendJsonString(Json, ChannelInfo.szChannelName);
		Json += ",\"physicalChannel\":";
		Json += IntToString(ChannelInfo.PhysicalChannel);
		Json += ",\"remoteControlKeyId\":";
		Json += IntToString(ChannelInfo.RemoteControlKeyID);
		Json += ",\"networkId\":";
		Json += IntToString(ChannelInfo.NetworkID);
		Json += ",\"transportStreamId\":";
		Json += IntToString(ChannelInfo.TransportStreamID);
		Json += ",\"serviceId\":";
		Json += IntToString(ChannelInfo.ServiceID);
		Json += ",\"disabled\":";
		Json += (ChannelInfo.Flags & TVTest::CHANNEL_FLAG_DISABLED) != 0 ? "true" : "false";
		Json += '}';
	} else {
		Json += "\"channel\":null";
	}

	Json += ',';

	int NumServices = 0;
	const int ServiceIndex = m_pApp->GetService(&NumServices);
	bool fServiceAdded = false;
	if (ServiceIndex >= 0) {
		TVTest::ServiceInfo ServiceInfo = {};
		ServiceInfo.Size = sizeof(ServiceInfo);
		if (m_pApp->GetServiceInfo(ServiceIndex, &ServiceInfo)) {
			Json += "\"service\":{\"name\":";
			AppendJsonString(Json, ServiceInfo.szServiceName);
			Json += ",\"serviceId\":";
			Json += IntToString(ServiceInfo.ServiceID);
			Json += '}';
			fServiceAdded = true;
		}
	}
	if (!fServiceAdded)
		Json += "\"service\":null";

	Json += ",\"volume\":";
	Json += IntToString(m_pApp->GetVolume());
	Json += ",\"mute\":";
	Json += m_pApp->GetMute() ? "true" : "false";
	Json += ",\"window\":";
	Json += BuildWindowJson();
	Json += ",\"caption\":";
	Json += BuildCaptionJson();
	Json += '}';

	return Json;
}


std::string CWebApiPlugin::BuildDriversJson()
{
	WCHAR CurrentName[512] = {};
	const int CurrentLength = m_pApp->GetDriverName(CurrentName, _countof(CurrentName));
	const std::wstring Current(CurrentName, CurrentLength > 0 ? CurrentLength : 0);

	std::string Json = "{\"current\":";
	AppendJsonString(Json, Current);
	Json += ",\"drivers\":[";

	for (int i = 0;; i++) {
		WCHAR Name[512] = {};
		const int Length = m_pApp->EnumDriver(i, Name, _countof(Name));
		if (Length <= 0)
			break;
		if (i > 0)
			Json += ',';
		const std::wstring Driver(Name, static_cast<size_t>(Length));
		Json += "{\"name\":";
		AppendJsonString(Json, Driver);
		Json += ",\"current\":";
		Json += Driver == Current ? "true" : "false";
		Json += '}';
	}

	Json += "]}";
	return Json;
}


bool CWebApiPlugin::BuildChannelsJson(
	const std::string &Driver, std::string *pJson, std::string *pError)
{
	std::wstring DriverName = Utf8Decode(Driver);
	if (DriverName.empty()) {
		WCHAR Name[512] = {};
		const int Length = m_pApp->GetDriverName(Name, _countof(Name));
		if (Length > 0)
			DriverName.assign(Name, static_cast<size_t>(Length));
	}
	if (DriverName.empty()) {
		if (pError)
			*pError = "BonDriver がありません";
		return false;
	}

	TVTest::DriverTuningSpaceList List = {};
	List.Flags = TVTest::DRIVER_TUNING_SPACE_LIST_FLAG_NONE;
	if (!m_pApp->GetDriverTuningSpaceList(DriverName.c_str(), &List)) {
		if (pError)
			*pError = "チャンネル一覧を取得できませんでした";
		return false;
	}

	std::string Json = "{\"driver\":";
	AppendJsonString(Json, DriverName);
	Json += ",\"spaces\":[";

	for (DWORD i = 0; i < List.NumSpaces; i++) {
		TVTest::DriverTuningSpaceInfo *pSpace = List.SpaceList[i];
		if (pSpace == nullptr || pSpace->pInfo == nullptr)
			continue;
		if (Json.back() != '[')
			Json += ',';
		Json += "{\"index\":";
		Json += IntToString(i);
		Json += ",\"name\":";
		AppendJsonString(Json, pSpace->pInfo->szName);
		Json += ",\"type\":";
		AppendJsonString(Json, std::string(SpaceTypeName(pSpace->pInfo->Space)));
		Json += ",\"channels\":[";

		for (DWORD j = 0; j < pSpace->NumChannels; j++) {
			TVTest::ChannelInfo *pChannel = pSpace->ChannelList[j];
			if (pChannel == nullptr)
				continue;
			if (Json.back() != '[')
				Json += ',';
			Json += "{\"index\":";
			Json += IntToString(pChannel->Channel);
			Json += ",\"name\":";
			AppendJsonString(Json, pChannel->szChannelName);
			Json += ",\"physicalChannel\":";
			Json += IntToString(pChannel->PhysicalChannel);
			Json += ",\"remoteControlKeyId\":";
			Json += IntToString(pChannel->RemoteControlKeyID);
			Json += ",\"networkId\":";
			Json += IntToString(pChannel->NetworkID);
			Json += ",\"transportStreamId\":";
			Json += IntToString(pChannel->TransportStreamID);
			Json += ",\"serviceId\":";
			Json += IntToString(pChannel->ServiceID);
			Json += ",\"disabled\":";
			Json += (pChannel->Flags & TVTest::CHANNEL_FLAG_DISABLED) != 0 ? "true" : "false";
			Json += '}';
		}

		Json += "]}";
	}

	Json += "]}";
	m_pApp->FreeDriverTuningSpaceList(&List);

	*pJson = Json;
	return true;
}


std::string CWebApiPlugin::BuildVolumeJson()
{
	std::string Json = "{\"volume\":";
	Json += IntToString(m_pApp->GetVolume());
	Json += ",\"mute\":";
	Json += m_pApp->GetMute() ? "true" : "false";
	Json += '}';
	return Json;
}


std::string CWebApiPlugin::BuildWindowJson()
{
	const HWND hwnd = m_pApp->GetAppWindow();

	// 最大化は全画面表示 (Alt+Enter 相当) で行うため、
	// 全画面表示中も maximized を true として返す。
	const bool Maximized =
		m_pApp->GetFullscreen() || (hwnd != nullptr && ::IsZoomed(hwnd));

	std::string Json = "{\"maximized\":";
	Json += Maximized ? "true" : "false";
	Json += ",\"fullscreen\":";
	Json += m_pApp->GetFullscreen() ? "true" : "false";
	// 表示倍率 (% 単位)。再生していない場合は 0。
	Json += ",\"zoom\":";
	Json += IntToString(m_pApp->GetZoom());
	Json += '}';
	return Json;
}


std::string CWebApiPlugin::BuildCaptionJson()
{
	std::string Json = "{\"enabled\":";
	Json += IsCaptionPluginEnabled() ? "true" : "false";
	Json += ",\"plugin\":";
	AppendJsonString(Json, m_CaptionPlugin);
	Json += '}';
	return Json;
}


bool CWebApiPlugin::IsCaptionPluginEnabled() const
{
	if (m_CaptionWindowClass.empty())
		return false;

	// TVCaptionMod2 は有効な間だけメッセージ専用ウィンドウを作成する。
	// クラス名で検索し、同じプロセスのウィンドウだけを対象にする。
	HWND hwnd = nullptr;
	while ((hwnd = ::FindWindowEx(
				HWND_MESSAGE, hwnd, m_CaptionWindowClass.c_str(), nullptr)) != nullptr) {
		DWORD ProcessId = 0;
		::GetWindowThreadProcessId(hwnd, &ProcessId);
		if (ProcessId == ::GetCurrentProcessId())
			return true;
	}
	return false;
}


bool CWebApiPlugin::SetWindowScale(int Percent)
{
	LPCTSTR Command = nullptr;

	switch (Percent) {
	case 25:  Command = TEXT("Zoom25");  break;
	case 50:  Command = TEXT("Zoom50");  break;
	case 100: Command = TEXT("Zoom100"); break;
	default:  return false;
	}

	// メニューやサイドバーの [倍率] と同じコマンドを実行する。
	// 全画面表示の解除と最大化状態の復帰もコマンド側で処理される。
	return m_pApp->DoCommand(Command);
}


bool CWebApiPlugin::SetMaximized(bool fMaximize)
{
	const HWND hwnd = m_pApp->GetAppWindow();
	if (hwnd == nullptr)
		return false;

	// SW_MAXIMIZE ではタスクバーを除いた作業領域までしか広がらない。
	// Alt+Enter と同じ全画面表示を使い、画面全体を覆う。
	if (m_pApp->GetFullscreen() != fMaximize) {
		if (!m_pApp->SetFullscreen(fMaximize))
			return false;
	}

	// 通常の最大化状態から全画面表示に入った場合に備え、
	// 解除時は元のウィンドウ状態に戻す。
	if (!fMaximize && ::IsZoomed(hwnd))
		::ShowWindow(hwnd, SW_RESTORE);

	return m_pApp->GetFullscreen() == fMaximize;
}


bool CWebApiPlugin::SetFullscreen(bool fFullscreen)
{
	if (m_pApp->GetFullscreen() == fFullscreen)
		return true;
	return m_pApp->SetFullscreen(fFullscreen);
}


bool CWebApiPlugin::SetCaptionEnabled(bool fEnable)
{
	if (IsCaptionPluginEnabled() == fEnable)
		return true;
	if (m_CaptionPlugin.empty())
		return false;

	// プラグインの有効/無効コマンドは「.tvtp のファイル名」で実行できる。
	if (!m_pApp->DoCommand(m_CaptionPlugin.c_str()))
		return false;

	return IsCaptionPluginEnabled() == fEnable;
}


void CWebApiPlugin::BroadcastStatus()
{
	m_fNotifyPending = false;
	if (!m_Server.IsRunning())
		return;
	m_Server.Broadcast("status", BuildStatusJson());
}


LRESULT CALLBACK CWebApiPlugin::WndProc(
	HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	if (uMsg == WM_NCCREATE) {
		const LPCREATESTRUCT pcs = reinterpret_cast<LPCREATESTRUCT>(lParam);
		::SetWindowLongPtr(
			hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pcs->lpCreateParams));
	} else {
		CWebApiPlugin *pThis = reinterpret_cast<CWebApiPlugin*>(
			::GetWindowLongPtr(hwnd, GWLP_USERDATA));
		if (pThis) {
			if (uMsg == WM_WEBAPI_REQUEST) {
				pThis->ProcessJobQueue();
				return 0;
			}
			if (uMsg == WM_WEBAPI_NOTIFY) {
				pThis->BroadcastStatus();
				return 0;
			}
		}
	}

	return ::DefWindowProc(hwnd, uMsg, wParam, lParam);
}


LRESULT CALLBACK CWebApiPlugin::EventCallback(
	UINT Event, LPARAM lParam1, LPARAM lParam2, void *pClientData)
{
	CWebApiPlugin *pThis = static_cast<CWebApiPlugin*>(pClientData);

	switch (Event) {
	case TVTest::EVENT_PLUGINENABLE:
		pThis->OnEnable(lParam1 != 0);
		break;

	case TVTest::EVENT_PLUGINSETTINGS:
		pThis->OnSettings(reinterpret_cast<HWND>(lParam1));
		break;

	case TVTest::EVENT_CHANNELCHANGE:
	case TVTest::EVENT_SERVICECHANGE:
	case TVTest::EVENT_DRIVERCHANGE:
	case TVTest::EVENT_VOLUMECHANGE:
	case TVTest::EVENT_FULLSCREENCHANGE:
		if (pThis->m_hwndMsg != nullptr
				&& !pThis->m_fNotifyPending.exchange(true)) {
			if (!::PostMessage(pThis->m_hwndMsg, WM_WEBAPI_NOTIFY, 0, 0))
				pThis->m_fNotifyPending = false;
		}
		break;
	}

	return 0;
}


bool CWebApiPlugin::ShowSettingsDialog(HWND hwndOwner)
{
	TVTest::ShowDialogInfo Info = {};
	Info.Flags = 0;
	Info.hinst = g_hinstDLL;
	Info.pszTemplate = MAKEINTRESOURCE(IDD_SETTINGS);
	Info.pMessageFunc = SettingsDlgProc;
	Info.pClientData = this;
	Info.hwndOwner = hwndOwner;

	return m_pApp->ShowDialog(&Info) == IDOK;
}


INT_PTR CALLBACK CWebApiPlugin::SettingsDlgProc(
	HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam, void *pClientData)
{
	CWebApiPlugin *pThis = static_cast<CWebApiPlugin*>(pClientData);

	switch (uMsg) {
	case WM_INITDIALOG:
		::SetDlgItemText(hDlg, IDC_SETTINGS_BIND, pThis->m_BindAddress.c_str());
		::SetDlgItemInt(hDlg, IDC_SETTINGS_PORT, pThis->m_Port, FALSE);
		::SetDlgItemText(hDlg, IDC_SETTINGS_TOKEN, pThis->m_Token.c_str());
		return TRUE;

	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDC_SETTINGS_GENERATE:
			::SetDlgItemText(hDlg, IDC_SETTINGS_TOKEN, GenerateToken().c_str());
			return TRUE;

		case IDOK:
			{
				WCHAR Buffer[1024];
				::GetDlgItemText(hDlg, IDC_SETTINGS_BIND, Buffer, _countof(Buffer));
				std::wstring BindAddress = Buffer;
				if (BindAddress.empty())
					BindAddress = TEXT("127.0.0.1");

				BOOL fTranslated = FALSE;
				const int Port = static_cast<int>(
					::GetDlgItemInt(hDlg, IDC_SETTINGS_PORT, &fTranslated, FALSE));
				if (!fTranslated || Port < 1 || Port > 65535) {
					::MessageBox(
						hDlg, TEXT("ポート番号は 1 から 65535 の範囲で指定してください。"),
						nullptr, MB_OK | MB_ICONEXCLAMATION);
					return TRUE;
				}

				::GetDlgItemText(hDlg, IDC_SETTINGS_TOKEN, Buffer, _countof(Buffer));
				std::wstring Token = Buffer;
				if (Token.empty())
					Token = GenerateToken();

				pThis->m_BindAddress = BindAddress;
				pThis->m_Port = Port;
				pThis->m_Token = Token;

				::EndDialog(hDlg, IDOK);
			}
			return TRUE;

		case IDCANCEL:
			::EndDialog(hDlg, IDCANCEL);
			return TRUE;
		}
		return TRUE;
	}

	return FALSE;
}


// プラグインクラスのインスタンスを生成する
TVTest::CTVTestPlugin *CreatePluginClass()
{
	return new CWebApiPlugin;
}
