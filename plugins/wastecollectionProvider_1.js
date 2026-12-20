//<provider>1</provider><version>1.0.5</version><parms>"zipcode,housenr"</parms>
//mijnafvalwijzer,nl (also used for provider 13, 22 and 31)

	// Gemeente Utrecht (incl. Vleuten, Leidsche Rijn, De Meern) leaves mijnafvalwijzer.nl at the
	// end of 2026 and uses the new Afvalapp Utrecht (Burgerportaal). Based on the public
	// martijnvwezel/afvalapp-utrecht-ha integration (MIT). Needs a wastefetch that passes
	// request headers (setRequestHeader) and the HTTP status. Returns true when it wrote the dates.
	var UTRECHT_KEY = "AIzaSyA6NkRqJypTfP-cjWzrZNFJzPUbBaGjOdk";
	var UTRECHT_BASE = "https://europe-west3-burgerportaal-production.cloudfunctions.net/exposed/organisations/452048812597339479";

	function utrechtRequest(method, url, body, token) {
		var x = new XMLHttpRequest();
		x.open(method, url, true);
		if (body) { x.setRequestHeader("Content-Type", "application/json"); }
		if (token) { x.setRequestHeader("authorization", token); }
		x.send(body);
		if (x.status != 200) { return null; }
		try { return JSON.parse(x.responseText); } catch (e) { return null; }
	}

	function wasteTypeUtrecht(fraction) {
		switch (String(fraction).toUpperCase()) {
			case "GFT": case "GFTE": case "GFT+E": return 3;
			case "PK": case "OPK": case "PAPIER": return 2;
			case "REST": case "RST": case "RESTAFVAL": return 0;
			case "PMD": case "PBD": return 1;
			case "TEXTIEL": return 5;
			case "KCA": return 7;
			case "GROF": case "GROFVUIL": return 8;
			case "KERST": case "KERSTBOOM": return "#";
			default: return "?";
		}
	}

	function readCalendarUtrecht(wasteZipcode, wasteHouseNr, extraDates, enableCreateICS) {
		var zip = String(wasteZipcode).replace(/\s/g, "").toUpperCase();
		var pc = parseInt(zip.substring(0, 4), 10);
		if (!(pc >= 3400 && pc <= 3599) || !/^[0-9]{4}[A-Z]{2}$/.test(zip)) { return false; }
		var m = /^\s*([0-9]+)\s*[-\s]?\s*([A-Za-z0-9]*)\s*$/.exec(String(wasteHouseNr));
		if (!m) { return false; }
		var wantAdd = m[2].toUpperCase();

		// The postcode range 3400-3599 also holds towns outside Utrecht (Nieuwegein, IJsselstein, ...)
		// that stay on mijnafvalwijzer. Only an address the Utrecht API does not know goes there.
		// An Utrecht address that fails to load is NOT sent to mijnafvalwijzer: it is closing for
		// Utrecht, so the dates from the last good fetch stay.
		var auth = utrechtRequest("POST", "https://www.googleapis.com/identitytoolkit/v3/relyingparty/signupNewUser?key=" + UTRECHT_KEY, '{"returnSecureToken":true}', null);
		if (!auth || !auth.idToken) { return false; }
		// The address id of a house does not change: keep it (wastefetch key/value store).
		var cacheKey = "utrecht_" + zip + "_" + m[1] + "_" + wantAdd;
		var addressId = (typeof __kv_get == "function") ? __kv_get(cacheKey) : "";
		var rows = null;
		var k;
		if (!addressId) {
			var list = utrechtRequest("GET", UTRECHT_BASE + "/address?zipcode=" + zip + "&housenumber=" + m[1], null, auth.idToken);
			if (!list || !list.length) { return false; }   // not known in Utrecht
			// Order: the typed addition, then no addition, then the others. A building can have
			// an address without a pickup schedule (the API answers 204) next to units 122A, 122B
			// that do: the first one with a schedule is used, and its id is kept.
			var order = [];
			for (k = 0; k < list.length; k++) {
				if (String(list[k].addition || "").toUpperCase() == wantAdd) { order.push(list[k]); }
			}
			for (k = 0; k < list.length; k++) {
				if (String(list[k].addition || "").toUpperCase() != wantAdd && !list[k].addition) { order.push(list[k]); }
			}
			for (k = 0; k < list.length; k++) {
				if (String(list[k].addition || "").toUpperCase() != wantAdd && list[k].addition) { order.push(list[k]); }
			}
			for (k = 0; k < order.length && k < 4 && !(rows && rows.length); k++) {
				rows = utrechtRequest("GET", UTRECHT_BASE + "/address/" + order[k].addressId + "/calendar", null, auth.idToken);
				if (rows && rows.length) {
					addressId = String(order[k].addressId);
					if (typeof __kv_set == "function") { __kv_set(cacheKey, addressId); }
				}
			}
		} else {
			rows = utrechtRequest("GET", UTRECHT_BASE + "/address/" + addressId + "/calendar", null, auth.idToken);
		}
		if (!rows || !rows.length) {
			// Utrecht address, no answer: keep the old dates. Forget the stored id, so the next
			// round looks the address up again.
			if (typeof __kv_set == "function") { __kv_set(cacheKey, ""); }
			return true;
		}

		var dates = [];
		var seen = {};
		for (k = 0; k < rows.length; k++) {
			var line = String(rows[k].collectionDate).substring(0, 10) + "," + wasteTypeUtrecht(rows[k].fraction);
			if (!seen[line]) { seen[line] = 1; dates.push(line); }
		}
		var tmp = sortArray2(dates, extraDates);
		wasteDatesString = "";
		for (k = 0; k < tmp.length; k++) { wasteDatesString = wasteDatesString + tmp[k] + "\n"; }
		writeWasteDates(wasteDatesString, enableCreateICS);
		return true;
	}

	function readCalendar(wasteZipcode, wasteHouseNr, extraDates, enableCreateICS, wasteICSId, wasteStreet, wasteStreetName, wasteCity, wasteFullICSUrl) {
		if (readCalendarUtrecht(wasteZipcode, wasteHouseNr, extraDates, enableCreateICS)) { return; }
		readCalendarMijnafvalwijzer(wasteZipcode, wasteHouseNr, extraDates, enableCreateICS, wasteICSId, wasteStreet, wasteStreetName, wasteCity, wasteFullICSUrl);
	}

	function readCalendarMijnafvalwijzer(wasteZipcode, wasteHouseNr, extraDates, enableCreateICS, wasteICSId, wasteStreet, wasteStreetName, wasteCity, wasteFullICSUrl) {
	
		var i = 0;
		var j = 0;
		var k = 0;
		var l = 0;
		var endList = 0;

		wasteDatesString = "";
		var wasteType = "";
		var wasteCodeHTML = "";
		var resultDates = [];
		var mijnAfvalwijzerDates = [];
		var wasteDateYMD = "";
		var wasteYear = "";

		var xmlhttp = new XMLHttpRequest();
		xmlhttp.onreadystatechange=function() {
			if (xmlhttp.readyState == 4) {
				if (xmlhttp.status == 200) {
					var aNode = xmlhttp.responseText;

					// read specific waste collection dates

					i = aNode.indexOf("jaar-");
					j = aNode.indexOf('"', i);
					wasteYear = aNode.substring(i + 5,j);

					i = aNode.indexOf("#waste-", i);
					aNode = aNode.slice(i);
					i = 0;

					endList = aNode.indexOf("month-sections");  //stop here

					if ( i < endList) {
						while (i < endList) {
							j = aNode.indexOf('"', i);
							wasteCodeHTML = aNode.substring(i + 7,j);
							j = aNode.indexOf('"' + wasteCodeHTML, i);

							k = aNode.indexOf('span-line-break', j);
							l = aNode.indexOf('<', k);

							resultDates =  aNode.substring(k + 1, l).split(" ");
	
							if (resultDates.length == 4) {
								wasteDateYMD = resultDates[3] + "-" + decodeMonth(resultDates[2]) + "-" + resultDates[1];
							} else {
								wasteDateYMD = wasteYear + "-" + decodeMonth(resultDates[2]) + "-" + resultDates[1];
							}

							if ((wasteCodeHTML == "rest- & gft-afval") || (wasteCodeHTML == "rest-gft") || (wasteCodeHTML == "restafval & gft") || (wasteCodeHTML == "restgft")) {   //split rest & gft in two dates
								wasteType = wasteTypeMijnafvalwijzer("restafval");
								i = aNode.indexOf("date");
								mijnAfvalwijzerDates .push(wasteDateYMD + "," + wasteType);
								wasteType = wasteTypeMijnafvalwijzer("gft");
								mijnAfvalwijzerDates .push(wasteDateYMD + "," + wasteType);
							} else {
								if ((wasteCodeHTML == "papier\\/pmd") || (wasteCodeHTML == "dhm")) {   //split papier and pmd in two dates
									wasteType = wasteTypeMijnafvalwijzer("papier");
									i = aNode.indexOf("date");
									mijnAfvalwijzerDates .push(wasteDateYMD + "," + wasteType);
									wasteType = wasteTypeMijnafvalwijzer("pmd");
									mijnAfvalwijzerDates .push(wasteDateYMD + "," + wasteType);		
								} else {
									wasteType = wasteTypeMijnafvalwijzer(wasteCodeHTML);
									i = aNode.indexOf("date");
									mijnAfvalwijzerDates .push(wasteDateYMD + "," + wasteType);
								}
							}

							i = aNode.indexOf("#waste-", l);
						}
					}

					var tmp = sortArray2(mijnAfvalwijzerDates , extraDates);
					for (i = 0; i < tmp.length; i++) {
						wasteDatesString = wasteDatesString + tmp[i] + "\n";
					}
					writeWasteDates(wasteDatesString, enableCreateICS);
				}
			}
		}
		xmlhttp.open("GET", "https://www.mijnafvalwijzer.nl/nl/" + wasteZipcode + "/" + wasteHouseNr, true);
		xmlhttp.send();
	}

	function decodeMonth(month) {

		switch (month) {
			case "januari": return "01";
			case "februari": return "02";
			case "maart": return "03";
			case "april": return "04";
			case "mei": return "05";
			case "juni": return "06";
			case "juli": return "07";
			case "augustus": return "08";
			case "september": return "09";
			case "oktober": return "10";
			case "november": return "11";
			case "december": return "12";
			default: break;
		}
		return "??";
	}

	function wasteTypeMijnafvalwijzer(shortName) {
			switch (shortName) {
				case "grofvuil": return 8;
				case "grofvuil\\/oud ijzer": return 8;
				case "tuinafval": return 4;
				case "papier": return 2;
				case "gft": return 3;
				case "gft-afval": return 3;
				case "gft+e(tensresten)": return 3;
				case "opk": return 2;
				case "pmd": return 1;
				case "milieubus": return 1;
				case "gft ": return 3;
				case "groente, fruit en tuinafval": return 3;
				case "pbd": return 2;
				case "restafval": return 0;
				case "takken": return 4;
				case "kerstbomen": return "#";
				case "papier & karton": return 2;
				case "papier en karton": return 2;
				case "papiercont": return 2;
				case "textiel": return 5;
				case "plastic verpakking & drankkartons": return 1;
				case "plastic, metalen en drankkartons": return 1;
				case "plastic": return 1;
				case "keukenafval": return 7;
				case "grofvuil (op afroep)": return 8;
				case "snoeihout (op afroep)": return 4;
				case "reinigen containers": return "z";
				default: break;
			}
		return "?";
	}

	function sortArray2(inputarray, extraDates) {
	
			var newArray = inputarray.concat(extraDates);
			newArray.sort();

			return newArray;
	}

	function writeWasteDates(wasteDatesString, enableCreateICS) {
   		var doc2 = new XMLHttpRequest();
   		doc2.open("PUT", "file:///var/volatile/tmp/wasteDates.txt");
		doc2.onreadystatechange=function() {
			if (doc2.readyState === 4){
				if (doc2.status === 0) {
					updateWasteIcon("no");
				}
			}
		}
   		doc2.send(wasteDatesString);

		// create ICS file for use in the calendar app when requested

		if (enableCreateICS) {
			var outputICS = "";
			var tmpICS = wasteDatesString.split("\n");

			for (var i = 0; i < tmpICS.length; i++) {
				if (tmpICS[i].length > 10) { 
					outputICS = outputICS + "BEGIN:VEVENT\r\n";
					outputICS = outputICS + "DTSTART;VALUE=DATE:" + tmpICS[i].substring(0,4) + tmpICS[i].substring(5,7) + tmpICS[i].substring(8,10) + "\r\n";
					outputICS = outputICS + "SUMMARY:" + wasteTypeFriendlyName(tmpICS[i].substring(11,12)) + "\r\n";
					outputICS = outputICS + "BEGIN:VEVENT\r\n";
				}
			}
   			var doc3 = new XMLHttpRequest();
   			doc3.open("PUT", "file:///var/volatile/tmp/wasteDates.ics");
   			doc3.send(outputICS);

		}
	}

