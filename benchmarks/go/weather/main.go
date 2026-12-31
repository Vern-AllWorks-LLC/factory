package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"os"
	"slices"
	"strings"
	"time"
)

type place struct {
	Name      string
	Latitude  float64
	Longitude float64
	Admin1    string
	Country   string
	Postcodes []string
}

type forecast struct {
	Daily struct {
		Time []string
		Code []int     `json:"weather_code"`
		High []float64 `json:"temperature_2m_max"`
		Low  []float64 `json:"temperature_2m_min"`
		Rain []*int    `json:"precipitation_probability_max"`
	}
}

const days = 5

var client = http.Client{Timeout: 15 * time.Second}

func get(address string, answer any) error {
	reply, err := client.Get(address)
	if err != nil {
		return err
	}
	defer reply.Body.Close()
	if reply.StatusCode != http.StatusOK {
		return fmt.Errorf("the weather service answered with status %d", reply.StatusCode)
	}
	return json.NewDecoder(reply.Body).Decode(answer)
}

func isZip(place string) bool {
	return len(place) == 5 && strings.Trim(place, "0123456789") == ""
}

func find(wanted string) (place, error) {
	name, region, _ := strings.Cut(wanted, ",")
	region = strings.TrimSpace(region)
	query := url.Values{"count": {"20"}, "language": {"en"}, "format": {"json"}, "name": {strings.TrimSpace(name)}}
	if isZip(wanted) {
		query.Set("countryCode", "US")
	}
	var answer struct{ Results []place }
	if err := get("https://geocoding-api.open-meteo.com/v1/search?"+query.Encode(), &answer); err != nil {
		return place{}, err
	}
	for _, p := range answer.Results {
		rightZip := !isZip(wanted) || slices.Contains(p.Postcodes, wanted)
		if rightZip && (region == "" || strings.EqualFold(p.Admin1, region) || strings.EqualFold(p.Country, region)) {
			return p, nil
		}
	}
	return place{}, fmt.Errorf("no place found for %s", wanted)
}

func sky(code int) string {
	switch {
	case code == 0:
		return "clear"
	case code >= 1 && code <= 3:
		return "cloudy"
	case code == 45, code == 48:
		return "fog"
	case code >= 51 && code <= 57:
		return "drizzle"
	case code >= 61 && code <= 67, code >= 80 && code <= 82:
		return "rain"
	case code >= 71 && code <= 77, code == 85, code == 86:
		return "snow"
	case code >= 95 && code <= 99:
		return "thunderstorms"
	}
	return "unknown"
}

func report(wanted string) error {
	p, err := find(wanted)
	if err != nil {
		return err
	}
	var f forecast
	err = get(fmt.Sprintf("https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"+
		"&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"+
		"&temperature_unit=fahrenheit&timezone=auto&forecast_days=%d", p.Latitude, p.Longitude, days), &f)
	if err != nil {
		return err
	}
	d, n := f.Daily, len(f.Daily.Time)
	if len(d.Code) != n || len(d.High) != n || len(d.Low) != n || len(d.Rain) != n {
		return errors.New("the forecast is incomplete")
	}
	region := p.Admin1
	if region == "" {
		region = p.Country
	}
	if region == "" || region == p.Name {
		fmt.Println(p.Name)
	} else {
		fmt.Printf("%s, %s\n", p.Name, region)
	}
	for i, date := range d.Time {
		chance := ""
		if d.Rain[i] != nil {
			chance = fmt.Sprintf(", %d%% chance of rain or snow", *d.Rain[i])
		}
		fmt.Printf("%s  %.0f to %.0f F, %s%s\n", date, d.Low[i], d.High[i], sky(d.Code[i]), chance)
	}
	return nil
}

func main() {
	wanted := strings.TrimSpace(strings.Join(os.Args[1:], " "))
	if wanted == "" {
		fmt.Fprintln(os.Stderr, "give a city or a ZIP code")
		os.Exit(2)
	}
	if err := report(wanted); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
