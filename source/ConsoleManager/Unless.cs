using System.Globalization;
using System.Windows;
using System.Windows.Data;

namespace ConsoleManager;

public sealed class Unless : IValueConverter
{
    public object Convert(object value, Type target, object parameter, CultureInfo culture)
        => value is true ? Visibility.Collapsed : Visibility.Visible;

    public object ConvertBack(object value, Type target, object parameter, CultureInfo culture) => value is not Visibility.Visible;
}
