//<provider>57</provider><version>1.0.0</version><parms>"zipcode,housenr"</parms>
//Afvalapp Utrecht (gemeente Utrecht, incl. Vleuten, Leidsche Rijn, De Meern). Replaces mijnafvalwijzer.nl for Utrecht.
//Data of the Utrechtse Afvalapp (Burgerportaal), the same source as the public martijnvwezel/afvalapp-utrecht-ha
//integration (MIT). Unofficial: not made or endorsed by Gemeente Utrecht.
//Needs a host that passes XMLHttpRequest request headers (setRequestHeader) and the HTTP status, and (optional)
//__kv_get / __kv_set to remember the address id.
//House number: type it with the addition, for example 118A or "118 A".

	var UTRECHT_KEY = "AIzaSyA6NkRqJypTfP-cjWzrZNFJzPUbBaGjOdk";   // public web key of the Afvalapp (anonymous sign-in)
	var UTRECHT_BASE = "https://europe-west3-burgerportaal-production.cloudfunctions.net/exposed/organisations/452048812597339479";

	function readCalendar(wasteZipcode, wasteHouseNr, extraDates, enableCreateICS, wasteICSId, wasteStreet, wasteStreetName, wasteCity, wasteFullICSUrl) {
		var zip = String(wasteZipcode).replace(/\s/g, "").toUpperCase();
		if (!/^[0-9]{4}[A-Z]{2}$/.test(zip)) { return; }
		var m = /^\s*([0-9]+)\s*[-\s]?\s*([A-Za-z0-9]*)\s*$/.exec(String(wasteHouseNr));
		if (!m) { return; }
		var wantAdd = m[2].toUpperCase();

		// Anonymous sign-in: a new ID token each round (valid 1 hour, rounds are further apart).
		var auth = utrechtRequest("POST", "https://www.googleapis.com/identitytoolkit/v3/relyingparty/signupNewUser?key=" + UTRECHT_KEY, '{"returnSecureToken":true}', null);
		if (!auth || !auth.idToken) { return; }

		// The address id of a house does not change: keep it when the host can.
		var cacheKey = "utrecht_" + zip + "_" + m[1] + "_" + wantAdd;
		var addressId = (typeof __kv_get == "function") ? __kv_get(cacheKey) : "";
		var k;
		var rows = null;
		if (!addressId) {
			var list = utrechtRequest("GET", UTRECHT_BASE + "/address?zipcode=" + zip + "&housenumber=" + m[1], null, auth.idToken);
			if (!list || !list.length) { return; }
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
			// No answer: the host keeps the dates of the last good round. Look the address up again next time.
			if (typeof __kv_set == "function") { __kv_set(cacheKey, ""); }
			return;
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
	}

	function utrechtRequest(method, url, body, idToken) {
		var x = new XMLHttpRequest();
		x.open(method, url, true);
		if (body) { x.setRequestHeader("Content-Type", "application/json"); }
		if (idToken) { x.setRequestHeader("authorization", idToken); }
		x.send(body);
		if (x.status != 200) { return null; }
		try { return JSON.parse(x.responseText); } catch (e) { return null; }
	}

	// API fraction -> waste code of the Toon app (see wasteTypeFriendlyName)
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
					outputICS = outputICS + "END:VEVENT\r\n";
				}
			}
   			var doc3 = new XMLHttpRequest();
   			doc3.open("PUT", "file:///var/volatile/tmp/wasteDates.ics");
   			doc3.send(outputICS);

		}
	}
