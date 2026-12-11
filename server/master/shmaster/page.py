"""The master's front page: the open rooms, the relays and who plays, a day at a time (app.py writes the numbers in)."""

REPOSITORY = "https://github.com/keklick1337/silent-hill-pc"

# The icon of the application (assets/icon/app_64.png), in the page itself: the page loads nothing else.
ICON = (
    "iVBORw0KGgoAAAANSUhEUgAAAEAAAABACAYAAACqaXHeAAAb1klEQVR42oWbeZRlVX3vP7+99znn3ltTV1XPNN00IHQrIoIDBpCI"
    "vifCUolTIFHCc+FTltG8ZEVjnj59yUocVoxmLU1EMOuhxigiTgGXJA+cCAYwoILNqCAtPVRV11x3Omfv/f7YZ7q3qnmne9fZ99ap"
    "e89v/v6GIwA79pyK8w6HJ1JaaVFOAZn3k4i8Q0QuFZH9IJtERIngERFBQAQRAEHCBpHBfTiK6yhfDx6+2vnqtffVub4HH67zHo8H"
    "7733iPfegV/03j/svb8F7681IgsOsM6pzDsnAgrF4V8/juzYfUrxjYhWCo8DRhH5oohcVhEjFWGSE1kyYIjwwJqK+Px1+MP1pA+w"
    "IP/hK04E4vPX6xiRMyDs64yqrvXefwvv3wysAso758iFZtSIwa6laNEiHufwb0TkqwUxIpJJoErlrwURHwRfMWAd4SWDqJ0rJmx0"
    "iA8/PIJ48BKIQjxSMEEk7L3f4K+91FTJ5XsDvNbDCt7/rkJ91SuRzDmvxzx6bGwKESUI3uH+VESuF1GISCoiCkQHtQ9HTrCURNaW"
    "EkGUQkTle0GJGjiH69TA322sWRsxTjbkXW6CUmOvAAoI5goZoMG/0eHWELlLKRHJFHp0YkqDd3h/uYh8VpQ4QXlETEVzTcLrTELV"
    "lpSEi1IbEF8xZiMG1H3KIBOGTUdqq2DC4G+HnI0WcAgezyu994+Af9B7dPABMCki8zmRLpd4jcAhaVMRwQZEPJM0a/Ks7tQPuMD8"
    "f3UesO9B2678ghv8XeUvXP16h/cq308BC0aU4L2/PnBZUhGJhtWyFEJB1Ibqe3xpVhGgOg/LSHLivZfKnPOz4Ct/4Cux1l4Gha9H"
    "j/KjB75LeUiBCPz1iLxBduw+ZZuIHMml7SXo8XGkWqj2MAPUECPqoXB9mKwsthYBSkp8GQarc7E4nmTx3uO8xztXXTOsLc6HaOmd"
    "5O9tM4hcld+xRdCFutb/MSRhjqMFG/9+kHgZpnyIId57RIpzrhG5rKUIjwMid4O2n3u9Ii4MMDm8ISA2OEWuMgKXSqkqlcOp1noC"
    "1bDkj+PUBrBDnfiCKZXVVyqQ0xuYEF6EfX5JfbmCEa6IlgOq5Yd2A+YQvu9Sg8j+nIhBx6cGiayHuODZhxmgUKrmNEvbruODmv3L"
    "4F16QOff6Zwjy2zOieIaGZB2qQSuIk0bhYjBOUeapkGLal9W8w4qv5lnGyVqSmmFKuJ3QURh6ypngFLVPmeC1hqtNQDOOZyrVNQY"
    "TWQMSmnA49wwcCktvhTIwuIy3V6POIrYNDGae3dX2jduSO19oM0jGKWYX1xieXkVrYSpyU0Yo7DWld9UZ0auAZNGa6VMFKG1FqV0"
    "SeggI/LXOVO01iitaXe6LC+tIiK0Wk1GWi3iKMJ5R7fXZ2Wti7OORjNhfGwEozWZrUkxV/vMWhaXVnjFhedyxv5TeeDAo9zxo3sZ"
    "HxtBaYN1FuU8ThzeO5wLWoJyeAdKFEeOznHWc/dx8cvP5zeHjnLj129F+kKr2cBZC0jdJArnpOWU/We6JEkkimKvtBKl6tpQMUPl"
    "zIiMYa3dZWWtzckn7eL8F5/F88/cx+4TtjM+NooxQQXX2h1mZud55PEnuef+Azzw0C+x1jI1ORGUOTdqUcLs3ALvftvl/N4Vr8V2"
    "O+hGi3/60tf5m09/nunJCbIsyzXMYZ3FWYdzFuccIsKhwzO89pKX8dm//zBkFkyTe378Y15zxTU0khitNc7ZKiK4MhJ42XfmOb7V"
    "ahEnCVqbnOgKrtZV3xjD7LEFTtixlbe95XVc+FvnMNJq0uv36fX6pFmGdx4RQWtFHEckSYz3nl89+TQ3/csd3HHnTxgbadFohPfX"
    "1rps3zrFdX/758zMLdDvp8RxxLYtU1z5zg9x8NARWo2ENMuw1uGsxdZWlqUsLi3zvW/fwObpSWZmjwGw91n7+KM/+XP+8Ytf44Qd"
    "W+n30zw8ujojMMYY4iSh0WigtS6JrWBrTrzWHJmd55UXncf73n0VjSRmbn6R+cUlBEGpeswH3/estTt471FKsX3rNB/446u46IIX"
    "8InPfoV+5hgfbdHppmzbujkQ6BxxHGGtI80ydmzfwuGZeZqtFiZNcdblhGdkmcU5y+qaY3pqkmYjod3pkCQxWZZBusYJO7ZhrS2C"
    "eZ4q1byvgFJKYbTGGIMxUX42GKPRxqC1Jo5jZucXec3FF/JX738nnW6XQ0dmcc4RGYPWKjgq57A2LOd9qTVKKVbW2hx8+igvfN5+"
    "Pvb+a2g0EjIbCA5xLnf4dRygNI1GQhInJEmDpBEE1Wg2aTab5dlEETY3hwoUCGmWUcJMkdq+coZGCnRX2L4qQpYCCd58aXmFZ59+"
    "Mn/2ris5enSWNLVEkcF7T2YtSRwx0hrFGF3wGmsdnV6fTqcLgFYKlOLQkVlO2rWda668jL+7/qsYrQllCF9ihQL7a50LwZgQ+r3G"
    "a4d1DqeDBtjMkmU60DcUaOpAbPBnwW3B1C4fgOg+FH1wztNPU95x1evppxn9foYxOpeUsG3zFEsrq9z380c4eOgo7U6XOI7ZtnmS"
    "U07axYk7t9Lp9lhd66C1IooMcwvL7H/WHqY2jTO/uIyojdGhElBKcg1TIczmuMOKIE4wUcTxjoLg9eCzYoIZQH819QlS0yyvtDlj"
    "36mcuf9ZzB5bKIlXSjExPsrXbrmDb3zn+ywur4abVrrkfrOZcMbpJ/MHb7qEnds3Mze/iPeekVaDpZU1ur1+jiPkGUiQIclW2d5w"
    "hWgYYdSxn4iUGWb9MEU8LpKN8lZyVNjt9jjnefvRWuGcQ6kgic1T43zun7/F579yKyfu3MbWLVNoEVAKlTPVWsdPf/E4j3zkWj74"
    "J2/ljH176fdTtFJc/8+3kmYOY0x1v+tICJ7a+eBXvHfBEboQAZy1pP0+mc2ekX8VVUWGWWmBCcAifLCIxdcyO2cdzjt279pOmmaQ"
    "m0SzmXDoyCzf/M4POPGE7USRwWYWJwoRX+UDSrFlehPtTo+//OQNXHjuWUxNjnPfA4/yq6cOM71pvNScdUog4KwjyzKyNCPL0oEw"
    "mGUZ1lm6vR7O2XUmXP+g41kAgLE24GalNdrpAUiM9zhrGW01cc7nXtqRxBEPH5ml1+8jAmma5kT7weTIhxuOI4N1jtu+fzfOQ6uZ"
    "MDHaGojnw7cpCGma0uv36PU1aZrmESYLji/XgH6vN5AjbnT441EPmCzL6PV6eO9rQChEhMhYOp0uaZYhKkDJIlkZaTZotzukaR/v"
    "GEiKhrPCLMsQpRgfbeW2CL1+sP80TUPcHq6RSM6Abo9eZEjTtAJBuQl458isfWYPIoMZaSgtBVPwXjBZltLrCdZailygWDaOWVlZ"
    "4eDTR7jgJWcHJinF6lqH/aft5eznns737ryX007ZE4oR3g8mUvWlFP0iPc41xGhDvx8YsE5RJeQIAQFmA3DYOVdlz3mmuu6PPYhS"
    "Ac/kuQvO4bzgcTgP4h0qy4Ij6XV79LpduvnqdLt0Oh2yLOWuu+9Dm6jkqPee1XaHj33w3fz2eefw4IHHmJ2bJ8uyXGrhM3q9Xlj9"
    "Pv1en37aJ03TfGWkWUqa2/ZGlcy6hy9guVIKrU2JEYwxmGgjRxqEFccxURQRRxFRHBFFYZlc2433jsyCcn5dXu+sZaTV4Lv/904O"
    "Hnya8bFRVlbX0FrT7fZoNBKu/fj7ufmW27n2/3yVx3/5aybGx5icHEdrTZaFqCHe45VHoUCBOIVSDu9V2cRYZ7ceImNIkpg4TlBK"
    "1zC8K0Na6a/W/b1HG0OSNIiTGPJ6ks8TKpVleO8xRa3MKYc4KSsxSoWbiOOI2bl5Pvy31/GZT3+EpZVVVI4Dut0eR3p9Xnfpy3nV"
    "y8/n1n/7IV+++bscePRXNBsNNk9PorXGE1LWctXqCjo3uzoPim2n12d1rUtkDGlmB+oD3ocqUK/XL6H4MAe11iSNhDhOEKSsKzhr"
    "SUWwma0hwby4UOegiCdNM3Zs28KXbvoXzj7r2bzt6is5+MQTZcbnvefQkRniOOINr/4v/M4lF3HXvT/jxm/9G/fefwCtNVs2T2G0"
    "xlOocdAwXdhnDp7q6t/vp5x2ym6UUoy0GsFMhoqdeEjTrMpFvKtcgCeouIlK2F4WT5XCe4fSCjNAfVVYG7Al5z07d2zjPR/8OFlm"
    "ueYdf8DCzAzLq2tEuR1a6zh0ZAatNee+4Exe+pJzePChx/nS12/jznt+xkirxeTEWAinKgClyuEOhqYiebrmytcRxxF5s2y9kyCE"
    "S2stSytrZJkd8PaFkJTSaBXMxrnQMSu00DB8FLX13NmJCN45tNbs3L6F9/3FJ7j/5w/xVx/4I/bs2cXszBydTg+tFcYETs8eW0CA"
    "k086gY9+4J3c+9OH+IcbbubJg0fYvnU6V9fB9HnY/kVgaWWV/99RftJAqBvilPjqVCvYAqiy80quWvmHVh3Y8DFF9eWkE3fyjVtv"
    "58JLr+QfrvsSURSxe/dOms0GaZbhnA8ZntYsLq3y9OEZnrvvZD7z0fdwyctfwqEjsxWVA1h+fc9ABrRk46WVegbi6x5l47dU8Ua9"
    "MVH3A1WDArwL6e+uHVvx3vO/PvwpLnrNW/nk33+eTqfL7hN3MjE+SmYt1jq0VmitmZtfYnm1zXvf9RaufMPFPH14Bo+vAZrBm6y3"
    "v21ZCjv+On5ClFPjqM0RFO+G/WAALaolNT8w0KAQj3ghTTOSOOak3SewttbhI5+8ns998WZe86qLePObLuU5+05lZWWNxaVltNYY"
    "o8myjKefPsrVV/4Os/OL3PKvd7Jr57YS09dNvJDmxPgoSRznPgA2BPsC1jqWl1cDKpQq8fHe5/XDwKggRFcy1XuHKQ2uZlH1CY2y"
    "QCG+6tnnJpH2U5rNhD2jO+n2+3zxxm9z07du45UXnccfXn0F+08/hcNHZmpZpGNmZo53X/0m7r3/F8zPL+bJTlo5OQ/OOybGR/nU"
    "577Ko796irGRVmDS8AAEIQoYpfjQe9+eM9qWjZXQX0jJbIbNsjK7tDYUUpxzmKorU0l/oJmQMygMKIT4IkjJCGsdzqWY3Ela67j1"
    "X3/Id2//d6556+/yP97xZhYWl+j30xw79JmenOD3X38xf/nx62i1mvTzZKrIUr2HJI458MivuOf+B5neNEFms9xtBHt1OMQL3V4P"
    "o3WJK8CWjsRaS6/Xo9/vk/bTsmwXGid9rLV1Dai1aIa6cNQcZfjvQpNCFQYWpFsQuW3LFJm1fPSTn+OxXz7Jpz72P5lfWAocN5r5"
    "xRVeeu7zmRwf5ejcfNCAAS0MmpfEhpFmTKsZk2W6Fv9DaBZAK3JcMZRN5klYt9Oh1+3S76dlRdg5h81CfqEKAgcdxxA8LTqz+HJf"
    "ByP1hp33Pi9Bw2mn7uHGb9zGdZ+/ia1bpkLaK0Kv12d6ahOnnbKbhYWl0NGtTYIUNcxer0e73aHTyVe7Q7fdod3u0M3fa7fbdDqd"
    "0h/UOIDNspz4Pv1cE/q9Hv1er8wuVRRFmCiqVYUjonKZEugYo2sVY4PR4VygubBM7vSqSvGundv41ne+T7vdzRsUwbMjwkm7d4ZM"
    "UATvQrOkWrXw5CuhVK204WGocGmRlQ5Xv8qebwnBQ4QyURRt0NYe7PcHuKrC4I0OJbHiWnW8dnkOe1vNBqvtNksraxhjclUE5zzj"
    "Y2PlZ7saEcVSovJUVqG9GvABPo9YAeWpHLuU/MJ5jxKVC0vjdA0OKwd5IhYYcJxCBgTiV9tt1tY6aBOczZbpqZDAPNOMTw5irHM0"
    "G42yZVY5V7B5X0FpVTawC112HlTRr9B6YFymWAIYa9BKSsKLKObzekCUa/eGYzXeY+IkrvqAw3MAOvQE9u45kbf/t8vZPD3JHT+8"
    "mxu//p3QfY102Qqrj8kVTYgkjlheWeN5z93HxPgYR2bmcmmF0Dq/sESjkYSMcUj6Ps/mTK0vUEalGvCJbEhqGNCAULtUtXrAoNlQ"
    "OkSTxEmpZnUtUFrT6/XZdcJOvvDZv2FqcoLVtTbnX3AuJ+3Zxcf+7nq2bplmdHSkaj7k56IatLy6SpwkXP2WN9Du9Eofr7Wi0+vz"
    "1NNHmRgfK33DwPyDB2MMURR8TTknUpMiBC3SSpUaUDEqNFbivAAywLyaJplGs0HeHh/QgiiKmJk5xqtfdRGbJsZ5/ImDRMZwbH6J"
    "N152MVOTm7jhy99k7tgCWmuiKMpvxNHLi5bbtm7hD6++gtNO3cux+UW01ljrGB1t8evfHObIzDGmp6cwJgo+gFCL8HkGGkWGJE6I"
    "44hMqZoau1KSBcgqfQCVMwwaMMQAfKlhgQGNBnGcYKJQIlJ5SywyhtGxPsZE9NMs/E4HTh8+MssFv3UOL3j+Gdz/wEM8/OgTzM4t"
    "0Ov3iaKILdOT7D99L+c87zlEeUdZ5/0E6xytZoPbf3BPrp6h6mOtCz0AVaA1RxzHNJsNGkmDVGcUJXzvCiaE/ERUUHmRoo8QvkeU"
    "Isq/Y5ABVaQwSZLQaDaJoqgsiRfefsuWaX7y0wO8+lUvY6TVot3ponUoes7OLRBFES8+50zOe9HZoW/vXCh0aIW1lpXVNiur7RAS"
    "gSyzTE2O89BjT3L3fb9gx/ZtrKyukiSNXAOkVHXnPUnSoDXSotlsYLJQBR4sjLoKrlM3ASkLInEcQnuRG5TJXekE45gkiYmiuDSB"
    "IjdoNBosLq1w3ee/xrv+++/jgbV26PEprcms5djCUl6BDVHA5wlH3noOYdMHiU6Mj7K82uYLN97C+NgIzWZCP82I4qgcoak7sSSJ"
    "abVaNFtNohy7F00c62z+PVLBhZofKJ1gFJxgmdMMTZmbJAnt58CA2khczsmtWzbz5FOH+fT1X+bKy1/D5ulJlpZWQ69AQEQjqgY4"
    "AMm9ustVNTKGqelNHD46xw1f+TZpZpmYGAcCkUmc4EJpkrwfg/OeRiO0v5uNJpm1A1jeWZvbf5hBQiTHEkEI1nmiKCZJEuI4CHeY"
    "eO993h4vw5ga8OiSO5mpyQkOHjrKxz99A//1ovN44VnPYWJijF6vT68fkor6EFQxUBEnEY0kptPpcced93L7D+9GRDE2OoK1DqXC"
    "/MDqWhudl8bSzBKZ4JDX2h3iOAr1/UI7VKj9Oa3z2R9YXlmln6aMj47S6SwD0Go2mV9YCi17GZpPrHXI9enPPuN/S8kdnzcd60UI"
    "i80y4siQZhn3/ewAP33gYZaWV4giw+hIi9FWk5GRJq1mQrOZEEeGLLMcOTrHXff8lG/ccjv3/fwAjSTGGBVwuAvTHkqEo3PHaDUb"
    "nHXG6SRxxOSmcb73o3u4+z8fpNlIQvrqq7mgcl7IhpGcpaVlFhYWedkFL2ZsbJStW6a5/2e/4B+/cCNJHJFlYZQmy2zZZAnttQy5"
    "7I1XuGarJXEce6V1MdlXDjv7om6XOxVRim6vR6fTRSnF+OgomzaNMTrSIjKGzFna7Q5Liyssrbax1jHSatBIkjAYta5EFVpt7XaH"
    "M/afyp4Td/Lrg4d44KHHGWk1BrLEevgKbbFQS0jTjJnZOfbu3sWLzjmT2blj3P6DuxCR8L15IbTKEYKteO+9XHLZ632rNZLbia4N"
    "OFdDjoU5hLnEanDK+zDQmGYZzrq8/h9AlE0ajKow/Fjg/OGEbUgjWV1rk2ZZCMEjzQr71wBQQbzNp0OKTpO1GUuLy6yutVEijI+P"
    "BoRZNlGGnjrJ96bf7/soikREvNJW6k+BQBio9Qip0qRK03IZijCpUYzCxpFBomIQSXAinLRylIOtaVQ54ztIejEU4wjXa+9oJjHN"
    "Rox3nl6vl1eHCvfusM5Xo3I52MqyvHWem+nkpnG8d7mqp1UmWZuBIIxMi/femX6vP2+MmaaQ7NCA86IyiCh2dBc5uTvPj8f3oPGY"
    "MFxQjsMKHiuKvtJMZF1e/dR/8Jk9F7JiGsTeoilS3CDxtjIY7zDOYlzGmorQtRG26oYdfQdd52m4rJwTrLfWQ0SwWFf727J4U9Uw"
    "BkGQx3u/YLrd7kMicr6zzimtNSJBzUVYVhGv7jzJj5o72NY7xivWnuDWeCdn9ueZ0U1WdYTksu2LpuEy2jpmZ3+RKTKS9jKzkcfa"
    "lJ6KiAn1ulXR7O8d5bFoE/t681y89iQfmzqbUdsnc+Hmus7Td+FZoXHXZ4ft8DBNEpfRt1UYLACRdx5VVnuHCa72uSk477323h0w"
    "nU77Vmft+WmaInmKGwmsiWGv9Pk9+xRzmWeCFLQhWj7GFf3H+InexKfNbk6TLhlCV2n+tPco/ynjzKmY30RjxGtLnOtmON8t8qHk"
    "NJo+o+sVW+jz3t4BPqz3MkWPvfSQhVkOes0UGV0HsXf8dXSED3en2Ctd3teY5xWLO/DOMS6WzA1KEzx9n5vWMxLva8VVd6ucsu85"
    "24wxR5IoYg3tX9ywctVIhwWnmBDHl3ujvD5Z44gzPOEjTlYpPS9MK4dRishl9BEmxHJf1uBEndHC8U07wW+rVTKEnvOcrDPaeQVu"
    "BMtt2SgvNW2OOc0hZxjBsl07xrCkCDGOX6aKEyJYdcJvUuHspmPNQoTLfVDeRRZoO/iLo0LPg8mTqfWOLw8B3kt4vJDtZmVp+WgU"
    "xzd3tHq9KJ39+6pE986rvI+keSzrccmJsJI5vr2Y8oM9Pd5ypIn3ihfFKV9YazCiwIjwcGb443HLpSOeb8+kvHtHn//oGd4zP8Kz"
    "TIb1ID48mPhoCi/dDqlzXDvneWBvjz87arh1NWJKOVKveLwn3LArY9V6PnRI+MROy00L8Os+JOLKzE9yCafOo4FsqHZZ1Q883pN5"
    "7yLv/c1Zmh2V8cnNxFE86fHzwQSUczkkNAI9D6e2DKmHwyncvK/JWx/v8XQacMGY8vkjNeFmRo1wciLctuT5+rMMX5l3fGfBMWmk"
    "KFij8PSc56QkALBHOp4LxoS7Vj1R7lNUnhBFITmlYz3LFhrK05AiOtTUG9DrHF8VQnP1dz5/aEqQKWuzBdm0ebtO077VWl8uyJdF"
    "icvLW4q85tfJS+WJEiYixWLmSVQV9nL8iwCpF/oeYgUTRrFmgxrqDQBAJ+9mNwSWHYyr+ghT+Jnl9hpJxRRX6D7DOKFm+zVbz9/L"
    "cZhT3vvLnfc3aq21Pu+F5/ljiwtibfYgwiqeVxJGiFJAeY/EApEEQlYzRyRFu62wsapepwVi8ShgzQYMoAocX8vWPBA+NzChKVUx"
    "ozp8/vRj+C4HtWox60JdnSHVh3nvPVmI3F6A94BcH0WR7Np8opPp6RPpZh2iSIt3znt4gyA3FVBYkIzw/KTKy12hQ1Y9CFSrAxbo"
    "MVd1qT+kMNy4qIHiDfuaFSF+w/2654s9ID7Hu97jcrXXtfD3JoGbEBHrnFdOI+NTW8omuwSJO2AE4Z9E5LLhJziHnwJbz4BqP8yQ"
    "GvlsfPgNXtZ6VH6D/YDkB9PdMtzhv4nnLcCqCMpL9fCRAIxPba1aaholgiMgt0lB3o5wqSDPRtiUP0/spUbZOmYM7487xfkMR9lx"
    "YpDQdURTEO4hwFs8ix7/MJ5bPP5arVgIRRYU1ocnx5WwPD/D/wMyfeURJ00aDwAAAABJRU5ErkJggg=="
)

FRONT_PAGE = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Silent Hill PC master server</title>
<link rel="icon" type="image/png" href="data:image/png;base64,__ICON__">
<style>
/* The look of the game's own menus: black, a grey serif with wide letters, yellow headings, the blue bar of a
   button, film grain and fog. No picture or font of the game is used. */
:root { --surface: #000; --panel: #07080a; --line: #2b2b2b; --text: #d0cdc6; --muted: #8d8a84; --head: #e0b83e;
        --bar: #4f97e8; --bar-hover: #a9c8ee; --on: #57c46a; }
* { box-sizing: border-box; }
html { background: #000; }
body { margin: 0; min-height: 100vh; color: var(--text); background:
         radial-gradient(ellipse at 50% 0%, rgba(120, 124, 130, 0.20), rgba(0, 0, 0, 0) 62%),
         radial-gradient(ellipse at 85% 110%, rgba(90, 96, 104, 0.14), rgba(0, 0, 0, 0) 55%), #000;
       font: 16px/1.55 "Palatino Linotype", Palatino, "Book Antiqua", "URW Palladio L", "Times New Roman", serif;
       letter-spacing: 0.04em; text-shadow: 0 0 6px rgba(200, 200, 200, 0.18); }
/* Film grain over everything, and the dark edges of the picture. */
body::before { content: ""; position: fixed; inset: 0; pointer-events: none; opacity: 0.11; z-index: 2;
  background-image: url("data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='180' height='180'><filter id='n'><feTurbulence type='fractalNoise' baseFrequency='0.9' numOctaves='2' stitchTiles='stitch'/><feColorMatrix values='0 0 0 0 1  0 0 0 0 1  0 0 0 0 1  0 0 0 1 0'/></filter><rect width='180' height='180' filter='url(%23n)'/></svg>"); }
body::after { content: ""; position: fixed; inset: 0; pointer-events: none; z-index: 1;
  background: radial-gradient(ellipse at center, rgba(0, 0, 0, 0) 45%, rgba(0, 0, 0, 0.78) 100%); }
main { position: relative; z-index: 3; max-width: 940px; margin: 0 auto; padding: 44px 20px 28px; }
h1 { font-size: 30px; font-weight: 400; margin: 0 0 6px; text-align: center; letter-spacing: 0.34em;
     text-transform: uppercase; color: #e4e1da; text-shadow: 0 0 14px rgba(220, 220, 220, 0.35); }
h1 small { display: block; font-size: 13px; letter-spacing: 0.5em; color: var(--muted); margin-top: 6px; }
h2 { font-size: 17px; font-weight: 400; margin: 0 0 2px; color: var(--head); letter-spacing: 0.1em;
     text-shadow: 0 0 8px rgba(224, 184, 62, 0.25); }
p { margin: 0; }
.lead { text-align: center; max-width: 640px; margin: 0 auto; }
.muted { color: var(--muted); }
.tiles { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 0; margin: 30px 0 26px;
         border-top: 1px solid var(--line); border-bottom: 1px solid var(--line); }
.tile { padding: 14px 12px 12px; text-align: center; }
.tile b { display: block; font-size: 34px; font-weight: 400; line-height: 1.15; color: #f0ede6;
          font-variant-numeric: tabular-nums; letter-spacing: 0.06em; }
.tile span { font-size: 13px; letter-spacing: 0.12em; text-transform: uppercase; }
.chart { position: relative; margin-bottom: 26px; padding: 0 2px; }
/* A heading sits on the blue bar the game's buttons are drawn on. */
.chart > h2 { display: inline-block; min-width: 190px; padding: 3px 22px 4px; margin: 0 0 8px; color: #f2f2f2;
  text-align: center; text-shadow: 0 1px 2px #000;
  background: linear-gradient(180deg, #0b2f66 0%, #2f86e0 45%, #7fc2ff 52%, #2f86e0 60%, #0b2f66 100%);
  -webkit-mask-image: linear-gradient(90deg, transparent, #000 14%, #000 86%, transparent);
  mask-image: linear-gradient(90deg, transparent, #000 14%, #000 86%, transparent); }
svg { display: block; width: 100%; height: auto; margin-top: 12px; }
svg text { fill: var(--muted); font-size: 11px; font-variant-numeric: tabular-nums; letter-spacing: 0; text-shadow: none;
           font-family: system-ui, sans-serif; }
.grid { stroke: var(--line); stroke-width: 1; }
.bar { fill: var(--bar); }
.hit { fill: transparent; }
.hit:hover + .bar, .bar.on { fill: var(--bar-hover); }
#tip { position: absolute; pointer-events: none; background: #000; border: 1px solid #5a5a5a; padding: 5px 10px;
       font-size: 14px; white-space: nowrap; display: none; z-index: 4; }
table { border-collapse: collapse; margin-top: 8px; font-variant-numeric: tabular-nums; }
th, td { text-align: right; padding: 4px 16px 4px 0; border-bottom: 1px solid #1c1c1c; }
th:first-child, td:first-child { text-align: left; }
th { color: var(--head); font-weight: 400; letter-spacing: 0.08em; }
.list table { width: 100%; }
.list th, .list td { text-align: left; white-space: nowrap; }
.scroll { overflow-x: auto; }
.dot { display: inline-block; width: 8px; height: 8px; margin-right: 8px; background: #6b6b6b; }
.dot.on { background: var(--on); box-shadow: 0 0 6px rgba(87, 196, 106, 0.7); }
details { margin-top: 12px; }
summary { cursor: pointer; color: var(--muted); }
footer { margin-top: 34px; padding-top: 16px; border-top: 1px solid var(--line); display: flex; flex-wrap: wrap;
         justify-content: center; gap: 8px 30px; text-align: center; }
a { color: #e4e1da; text-decoration: none; border-bottom: 1px solid #5a5a5a; }
a:hover { color: #fff; border-bottom-color: var(--bar); text-shadow: 0 0 10px rgba(127, 194, 255, 0.8); }
@media (prefers-reduced-motion: no-preference) {
  h1 { animation: breathe 7s ease-in-out infinite; }
  @keyframes breathe { 50% { opacity: 0.82; } }
}
</style>
</head>
<body>
<main>
<h1>Silent Hill PC<small>master server</small></h1>
<p class="muted lead">Rooms, the room browser and invitation codes of the game's multiplayer. Game traffic never
passes through it. <span id="now"></span></p>

<div class="tiles">
  <div class="tile"><b id="total">&ndash;</b><span class="muted">players, all time</span></div>
  <div class="tile"><b id="today">&ndash;</b><span class="muted">players today (UTC)</span></div>
  <div class="tile"><b id="online">&ndash;</b><span class="muted">in rooms now</span></div>
  <div class="tile"><b id="peak">&ndash;</b><span class="muted">most at one time</span></div>
</div>

<div class="chart list">
  <h2>Rooms</h2>
  <p class="muted" id="rooms-note">The public rooms open now. Private rooms are joined by an invitation code and are
  not shown.</p>
  <div class="scroll"><table id="rooms"><thead><tr><th>Room</th><th>Players</th><th>State</th><th>Map</th>
  <th>Difficulty</th><th>Mods</th><th>Game</th><th>Relay</th></tr></thead><tbody></tbody></table></div>
</div>

<div class="chart list">
  <h2>Relays</h2>
  <p class="muted">Servers that carry a game between players who cannot connect directly.</p>
  <div class="scroll"><table id="relays"><thead><tr><th>Relay</th><th>State</th></tr></thead><tbody></tbody></table></div>
</div>

<div class="chart">
  <h2>Players a day</h2>
  <p class="muted">Different players who hosted or joined a room each day (UTC), since the first one.</p>
  <svg id="plot" viewBox="0 0 880 260" role="img" aria-label="Players a day"></svg>
  <div id="tip"></div>
  <details><summary>The numbers as a table</summary>
    <table><thead><tr><th>Day</th><th>Players</th><th>Most at one time</th><th>Rooms</th></tr></thead>
    <tbody id="rows"></tbody></table>
  </details>
</div>

<footer>
  <a href="__REPO__">Silent Hill PC: the port's source</a>
  <a href="__REPO__/releases/latest">Download the latest release</a>
</footer>
</main>
<script type="application/json" id="data">__DATA__</script>
<script>
(() => {
  const NS = "http://www.w3.org/2000/svg";
  const el = (name, attrs, text) => {
    const e = document.createElementNS(NS, name);
    for (const k in attrs) e.setAttribute(k, attrs[k]);
    if (text !== undefined) e.textContent = text;
    return e;
  };
  const s = JSON.parse(document.getElementById("data").textContent);
  const byDay = new Map(s.days.map(d => [d.day, d]));
  // Every day from the first to today, the empty ones too.
  const days = [];
  const today = s.today;
  if (s.days.length) {
    for (let t = Date.parse(s.days[0].day + "T00:00:00Z"); ; t += 86400000) {
      const day = new Date(t).toISOString().slice(0, 10);
      days.push(byDay.get(day) || { day, players: 0, peak: 0, rooms: 0 });
      if (day >= today || days.length > 5000) break;
    }
  }
  const text = (id, v) => { document.getElementById(id).textContent = v; };
  text("total", s.total_players);
  text("today", (byDay.get(today) || { players: 0 }).players);
  text("online", s.now.players);
  text("peak", s.days.reduce((m, d) => Math.max(m, d.peak), 0));
  text("now", s.now.rooms + (s.now.rooms === 1 ? " room" : " rooms") + " open now, private ones included.");

  // Names come from players and relay owners: they go in as text, never as markup.
  const fill = (id, list, cells, empty) => {
    const body = document.querySelector("#" + id + " tbody");
    for (const item of list) {
      const tr = document.createElement("tr");
      for (const cell of cells(item)) {
        const td = document.createElement("td");
        if (cell && cell.dot !== undefined) {
          const dot = document.createElement("span");
          dot.className = "dot" + (cell.dot ? " on" : "");
          td.appendChild(dot);
          td.appendChild(document.createTextNode(cell.text));
        } else td.textContent = cell;
        tr.appendChild(td);
      }
      body.appendChild(tr);
    }
    if (!list.length) {
      const td = document.createElement("td");
      td.colSpan = 8; td.className = "muted"; td.textContent = empty;
      body.appendChild(document.createElement("tr")).appendChild(td);
    }
  };
  const short = name => String(name || "").replace(/^silenthill:/, "");
  fill("rooms", s.rooms, r => [
    (r.locked ? "🔒 " : "") + r.name,
    r.players + " / " + r.max_players,
    { dot: r.state === "waiting", text: r.state === "in_game" ? "In game" : "Waiting in the lobby" },
    short(r.map), r.difficulty, r.mods ? r.mods : "–", r.version, r.relay_name || "–",
  ], "No public rooms are open right now.");
  fill("relays", s.relays, r => [r.name, { dot: r.online, text: r.online ? "Online" : "Offline" }],
       "No relays are registered.");

  const rows = document.getElementById("rows");
  for (const d of days.slice().reverse()) {
    const tr = document.createElement("tr");
    for (const v of [d.day, d.players, d.peak, d.rooms]) {
      const td = document.createElement("td"); td.textContent = v; tr.appendChild(td);
    }
    rows.appendChild(tr);
  }

  const svg = document.getElementById("plot"), tip = document.getElementById("tip");
  // Drawn at the width it is shown at, so the axis text keeps its size on a phone.
  const W = Math.max(280, Math.round(svg.getBoundingClientRect().width) || 880), H = W < 500 ? 200 : 260;
  svg.setAttribute("viewBox", "0 0 " + W + " " + H);
  const L = 36, R = 8, T = 8, B = 24, pw = W - L - R, ph = H - T - B;
  if (!days.length) { svg.appendChild(el("text", { x: W / 2, y: H / 2, "text-anchor": "middle" }, "No games yet")); return; }
  const top = Math.max(4, ...days.map(d => d.players));
  const step = Math.max(1, Math.ceil(top / 4)), max = step * 4;
  for (let v = 0; v <= max; v += step) {
    const y = T + ph - ph * v / max;
    svg.appendChild(el("line", { class: "grid", x1: L, x2: W - R, y1: y, y2: y }));
    svg.appendChild(el("text", { x: L - 6, y: y + 4, "text-anchor": "end" }, v));
  }
  const slot = pw / Math.max(days.length, 14), gap = slot > 6 ? 2 : 0, bw = Math.max(1, Math.min(28, slot - gap));
  const labels = Math.max(1, Math.ceil(days.length / Math.max(2, Math.floor(pw / 100))));
  days.forEach((d, i) => {
    const x = L + slot * i + (slot - bw) / 2, h = ph * d.players / max, r = Math.min(4, bw / 2, h);
    const hit = el("rect", { class: "hit", x: L + slot * i, y: T, width: slot, height: ph });
    const y = T + ph - h;
    const bar = el("path", { class: "bar", d: h <= 0 ? "" :
      `M${x},${T + ph}V${y + r}Q${x},${y} ${x + r},${y}H${x + bw - r}Q${x + bw},${y} ${x + bw},${y + r}V${T + ph}Z` });
    hit.addEventListener("mousemove", ev => {
      const box = svg.parentNode.getBoundingClientRect();
      tip.textContent = d.day + ": " + d.players + (d.players === 1 ? " player" : " players") +
                        ", " + d.peak + " at one time, " + d.rooms + (d.rooms === 1 ? " room" : " rooms");
      tip.style.display = "block";
      tip.style.left = Math.min(ev.clientX - box.left + 12, box.width - tip.offsetWidth - 8) + "px";
      tip.style.top = (ev.clientY - box.top - 36) + "px";
    });
    hit.addEventListener("mouseleave", () => { tip.style.display = "none"; });
    svg.appendChild(hit); svg.appendChild(bar);
    if (i % labels === 0) svg.appendChild(el("text", { x: L + slot * i + slot / 2, y: H - 6, "text-anchor": "middle" }, d.day.slice(5)));
  });
})();
</script>
</body>
</html>
""".replace("__REPO__", REPOSITORY).replace("__ICON__", ICON)
